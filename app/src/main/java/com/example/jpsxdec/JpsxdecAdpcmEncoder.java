package com.example.jpsxdec;

import java.nio.charset.StandardCharsets;
import java.util.Arrays;

/**
 * Zero-allocation pure-Java XA-ADPCM and SPU-ADPCM encoders ported from jPSXdec
 * (XaAdpcmEncoder, SpuAdpcmEncoder, SoundUnitEncoder, K0K1Filter, VagWriter).
 */
public final class JpsxdecAdpcmEncoder {

    public static final int SAMPLES_PER_SOUND_UNIT = 28;
    public static final int XA_SOUND_GROUPS_PER_SECTOR = 18;
    public static final int XA_SAMPLES_PER_SECTOR_4BIT = SAMPLES_PER_SOUND_UNIT * 8 * XA_SOUND_GROUPS_PER_SECTOR; // 4032
    public static final int XA_SAMPLES_PER_SECTOR_8BIT = SAMPLES_PER_SOUND_UNIT * 4 * XA_SOUND_GROUPS_PER_SECTOR; // 2016

    public static final int SPU_FLAG_LOOP_END = 0x01;
    public static final int SPU_FLAG_LOOP_REPEAT = 0x02;
    public static final int SPU_FLAG_LOOP_START = 0x04;

    private JpsxdecAdpcmEncoder() {}

    /**
     * Stateful ADPCM predictor & sound-unit encoder for one mono channel (XA or SPU).
     * Reuses internal primitive scratch buffers for zero per-unit allocations.
     */
    public static final class ChannelEncoder {
        private final int adpcmBps;
        private final int encodeMin;
        private final int encodeMax;
        private final int maxRange;
        private final double[] k0Table;
        private final double[] k1Table;

        private double prev1 = 0.0;
        private double prev2 = 0.0;

        // Reusable scratch buffers (28 samples)
        private final byte[] tryEncoded = new byte[SAMPLES_PER_SOUND_UNIT];
        private final byte[] bestEncoded = new byte[SAMPLES_PER_SOUND_UNIT];

        public ChannelEncoder(int adpcmBps, boolean isSpu) {
            if (adpcmBps == 4) {
                this.adpcmBps = 4;
                this.encodeMin = -8;
                this.encodeMax = 7;
                this.maxRange = 12;
            } else if (adpcmBps == 8 && !isSpu) {
                this.adpcmBps = 8;
                this.encodeMin = -128;
                this.encodeMax = 127;
                this.maxRange = 8;
            } else {
                throw new IllegalArgumentException("Unsupported ADPCM bps=" + adpcmBps + " isSpu=" + isSpu);
            }
            this.k0Table = isSpu ? JpsxdecTables.SPU_K0 : JpsxdecTables.XA_K0;
            this.k1Table = isSpu ? JpsxdecTables.SPU_K1 : JpsxdecTables.XA_K1;
        }

        public void reset() {
            prev1 = 0.0;
            prev2 = 0.0;
        }

        /**
         * Encodes 28 PCM samples into {@code bestEncoded} and returns the byte sound parameter:
         * {@code ((filterIndex & 0xF) << 4) | (range & 0xF)}.
         */
        public byte encodeSoundUnit(short[] pcm28, int pcmOffset) {
            final int shiftTop = 16 - adpcmBps;
            final int filterCount = k0Table.length;

            int bestFilter = 0;
            int bestRange = 0;
            double bestPrev1 = prev1;
            double bestPrev2 = prev2;
            double bestMaxDelta = Double.POSITIVE_INFINITY;
            boolean foundUnclamped = false;

            for (int range = maxRange; range >= 0; range--) {
                final int bitsToShift = range - shiftTop;
                final double shiftScale = (bitsToShift < 0)
                        ? (1.0 / (double) (1 << -bitsToShift))
                        : (double) (1 << bitsToShift);

                for (int filter = 0; filter < filterCount; filter++) {
                    final double k0 = k0Table[filter];
                    final double k1 = k1Table[filter];
                    double p1 = prev1;
                    double p2 = prev2;
                    double maxDelta = 0.0;
                    boolean clamped = false;

                    for (int i = 0; i < SAMPLES_PER_SOUND_UNIT; i++) {
                        final short sample = pcm28[pcmOffset + i];
                        final double filtered = sample - k0 * p1 - k1 * p2;
                        long quant = Math.round(filtered * shiftScale);
                        if (quant < encodeMin) {
                            quant = encodeMin;
                            clamped = true;
                        } else if (quant > encodeMax) {
                            quant = encodeMax;
                            clamped = true;
                        }

                        final byte bEnc = (byte) quant;
                        tryEncoded[i] = bEnc;

                        // Early abort if already worse than an unclamped candidate and we aren't on fallback (0,0)
                        if (clamped && (foundUnclamped || range != 0 || filter != 0)) {
                            break;
                        }

                        final short topShort = (short) (bEnc << shiftTop);
                        final int rangeRemoved = topShort >> range;
                        final double decoded = rangeRemoved + k0 * p1 + k1 * p2;
                        p2 = p1;
                        p1 = decoded;

                        final double delta = Math.abs(decoded - sample);
                        if (delta > maxDelta) {
                            maxDelta = delta;
                        }
                    }

                    if (!clamped && (!foundUnclamped || maxDelta < bestMaxDelta)) {
                        foundUnclamped = true;
                        bestMaxDelta = maxDelta;
                        bestFilter = filter;
                        bestRange = range;
                        bestPrev1 = p1;
                        bestPrev2 = p2;
                        System.arraycopy(tryEncoded, 0, bestEncoded, 0, SAMPLES_PER_SOUND_UNIT);
                    } else if (!foundUnclamped && range == 0 && filter == 0) {
                        // All options clamped: fallback to range=0, filter=0 (matching jpsxdec)
                        bestFilter = 0;
                        bestRange = 0;
                        bestPrev1 = p1;
                        bestPrev2 = p2;
                        System.arraycopy(tryEncoded, 0, bestEncoded, 0, SAMPLES_PER_SOUND_UNIT);
                    }
                }
            }

            prev1 = bestPrev1;
            prev2 = bestPrev2;
            return (byte) (((bestFilter & 0xF) << 4) | (bestRange & 0xF));
        }

        public byte[] getLastEncodedSamples() {
            return bestEncoded;
        }
    }

    /**
     * Stateful XA-ADPCM sector encoder (18 sound groups = 2304 user bytes per sector).
     * Supports 4-bit and 8-bit, mono (1ch) and stereo (2ch), 18900 and 37800 Hz.
     */
    public static final class XaSectorEncoder {
        private final boolean stereo;
        private final boolean is4Bit;
        private final ChannelEncoder left;
        private final ChannelEncoder right;
        private final short[] unitPcmLeft = new short[SAMPLES_PER_SOUND_UNIT];
        private final short[] unitPcmRight = new short[SAMPLES_PER_SOUND_UNIT];
        private final byte[][] unitSamples = new byte[8][SAMPLES_PER_SOUND_UNIT];
        private final byte[] unitParams = new byte[8];

        public XaSectorEncoder(boolean stereo, int bitsPerSample) {
            this.stereo = stereo;
            if (bitsPerSample != 4 && bitsPerSample != 8) {
                throw new IllegalArgumentException("XA bitsPerSample must be 4 or 8: " + bitsPerSample);
            }
            this.is4Bit = (bitsPerSample == 4);
            this.left = new ChannelEncoder(bitsPerSample, false);
            this.right = stereo ? new ChannelEncoder(bitsPerSample, false) : null;
        }

        /**
         * Encodes 1 XA sector of interleaved PCM (4032 frames for 4-bit, 2016 frames for 8-bit)
         * and writes the 2304-byte XA user payload at {@code sectorOut[payloadOffset .. payloadOffset+2304]},
         * zeroing the trailing 20 padding bytes up to {@code payloadOffset+2324}.
         */
        public void encodeSector(short[] interleavedPcm, byte[] sectorOut, int payloadOffset) {
            int outPos = payloadOffset;
            int frameCursor = 0;
            final int unitsPerGroup = is4Bit ? 8 : 4;

            for (int sg = 0; sg < XA_SOUND_GROUPS_PER_SECTOR; sg++) {
                for (int su = 0; su < unitsPerGroup; ) {
                    if (stereo) {
                        for (int s = 0; s < SAMPLES_PER_SOUND_UNIT; s++, frameCursor += 2) {
                            unitPcmLeft[s] = interleavedPcm[frameCursor];
                            unitPcmRight[s] = interleavedPcm[frameCursor + 1];
                        }
                        unitParams[su] = left.encodeSoundUnit(unitPcmLeft, 0);
                        System.arraycopy(left.getLastEncodedSamples(), 0, unitSamples[su], 0, SAMPLES_PER_SOUND_UNIT);
                        su++;
                        unitParams[su] = right.encodeSoundUnit(unitPcmRight, 0);
                        System.arraycopy(right.getLastEncodedSamples(), 0, unitSamples[su], 0, SAMPLES_PER_SOUND_UNIT);
                        su++;
                    } else {
                        for (int s = 0; s < SAMPLES_PER_SOUND_UNIT; s++, frameCursor++) {
                            unitPcmLeft[s] = interleavedPcm[frameCursor];
                        }
                        unitParams[su] = left.encodeSoundUnit(unitPcmLeft, 0);
                        System.arraycopy(left.getLastEncodedSamples(), 0, unitSamples[su], 0, SAMPLES_PER_SOUND_UNIT);
                        su++;
                    }
                }

                if (is4Bit) {
                    // Sound parameters: 0,1,2,3, 0,1,2,3, 4,5,6,7, 4,5,6,7
                    for (int r = 0; r < 2; r++) {
                        for (int u = 0; u < 4; u++) sectorOut[outPos++] = unitParams[u];
                    }
                    for (int r = 0; r < 2; r++) {
                        for (int u = 4; u < 8; u++) sectorOut[outPos++] = unitParams[u];
                    }
                    // 4-bit nibble pairs: (1<<4)|0, (3<<4)|2, (5<<4)|4, (7<<4)|6
                    for (int s = 0; s < SAMPLES_PER_SOUND_UNIT; s++) {
                        sectorOut[outPos++] = (byte) (((unitSamples[1][s] & 0xF) << 4) | (unitSamples[0][s] & 0xF));
                        sectorOut[outPos++] = (byte) (((unitSamples[3][s] & 0xF) << 4) | (unitSamples[2][s] & 0xF));
                        sectorOut[outPos++] = (byte) (((unitSamples[5][s] & 0xF) << 4) | (unitSamples[4][s] & 0xF));
                        sectorOut[outPos++] = (byte) (((unitSamples[7][s] & 0xF) << 4) | (unitSamples[6][s] & 0xF));
                    }
                } else {
                    // 8-bit parameters: 0,1,2,3 repeated 4x
                    for (int r = 0; r < 4; r++) {
                        for (int u = 0; u < 4; u++) sectorOut[outPos++] = unitParams[u];
                    }
                    for (int s = 0; s < SAMPLES_PER_SOUND_UNIT; s++) {
                        sectorOut[outPos++] = unitSamples[0][s];
                        sectorOut[outPos++] = unitSamples[1][s];
                        sectorOut[outPos++] = unitSamples[2][s];
                        sectorOut[outPos++] = unitSamples[3][s];
                    }
                }
            }

            // Last 20 bytes of Mode 2 Form 2 user area are zeroed
            Arrays.fill(sectorOut, payloadOffset + 2304, payloadOffset + 2324, (byte) 0);
        }
    }

    /**
     * Stateful SPU-ADPCM 16-byte block encoder supporting mono or multi-channel streams.
     */
    public static final class SpuBlockEncoder {
        private final int channels;
        private final ChannelEncoder[] encoders;
        private final short[] channelPcm = new short[SAMPLES_PER_SOUND_UNIT];

        public SpuBlockEncoder(int channels) {
            if (channels < 1 || channels > 24) {
                throw new IllegalArgumentException("Invalid SPU channel count: " + channels);
            }
            this.channels = channels;
            this.encoders = new ChannelEncoder[channels];
            for (int c = 0; c < channels; c++) {
                this.encoders[c] = new ChannelEncoder(4, true);
            }
        }

        public void encodeSoundUnitChannel(int channelIdx, short[] interleavedPcm28, int flags, byte[] out16, int outOffset) {
            for (int i = 0, src = channelIdx; i < SAMPLES_PER_SOUND_UNIT; i++, src += channels) {
                channelPcm[i] = interleavedPcm28[src];
            }
            ChannelEncoder enc = encoders[channelIdx];
            out16[outOffset] = enc.encodeSoundUnit(channelPcm, 0);
            out16[outOffset + 1] = (byte) (flags & 0xFF);
            byte[] nibbles = enc.getLastEncodedSamples();
            for (int s = 0, dst = outOffset + 2; s < SAMPLES_PER_SOUND_UNIT; s += 2, dst++) {
                out16[dst] = (byte) (((nibbles[s + 1] & 0xF) << 4) | (nibbles[s] & 0xF));
            }
        }

        /** Writes 48-byte big-endian VAGp header (matching VagWriter / filefmt.c). */
        public static void writeVagHeader(byte[] out48, int dataByteSize, int sampleRateHz, String trackName) {
            Arrays.fill(out48, 0, 48, (byte) 0);
            out48[0] = 'V';
            out48[1] = 'A';
            out48[2] = 'G';
            out48[3] = 'p';
            // Version = 0x20 BE (v2.0 / standard VAGp)
            writeBe32(out48, 4, 0x20);
            writeBe32(out48, 12, dataByteSize);
            writeBe32(out48, 16, sampleRateHz);
            if (trackName != null && !trackName.isEmpty()) {
                byte[] nameBytes = trackName.getBytes(StandardCharsets.US_ASCII);
                int copyLen = Math.min(16, nameBytes.length);
                System.arraycopy(nameBytes, 0, out48, 32, copyLen);
            }
        }

        /** Writes 48-byte little-endian VAGi interleaved header (matching filefmt.c). */
        public static void writeVagiHeader(byte[] out48, int perChannelByteSize, int sampleRateHz, int interleave, int channels, String trackName) {
            Arrays.fill(out48, 0, 48, (byte) 0);
            out48[0] = 'V';
            out48[1] = 'A';
            out48[2] = 'G';
            out48[3] = 'i';
            writeLe32(out48, 4, 0x20);
            writeLe32(out48, 8, interleave);
            writeLe32(out48, 12, perChannelByteSize);
            writeLe32(out48, 16, sampleRateHz);
            out48[20] = (byte) (channels & 0xFF);
            if (trackName != null && !trackName.isEmpty()) {
                byte[] nameBytes = trackName.getBytes(StandardCharsets.US_ASCII);
                int copyLen = Math.min(16, nameBytes.length);
                System.arraycopy(nameBytes, 0, out48, 32, copyLen);
            }
        }

        private static void writeBe32(byte[] b, int off, int v) {
            b[off] = (byte) ((v >>> 24) & 0xFF);
            b[off + 1] = (byte) ((v >>> 16) & 0xFF);
            b[off + 2] = (byte) ((v >>> 8) & 0xFF);
            b[off + 3] = (byte) (v & 0xFF);
        }

        private static void writeLe32(byte[] b, int off, int v) {
            b[off] = (byte) (v & 0xFF);
            b[off + 1] = (byte) ((v >>> 8) & 0xFF);
            b[off + 2] = (byte) ((v >>> 16) & 0xFF);
            b[off + 3] = (byte) ((v >>> 24) & 0xFF);
        }
    }
}
