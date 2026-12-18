package com.example.jpsxdec;

import com.example.nativebridge.PsxAvEncCallback;

import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.io.RandomAccessFile;
import java.util.Arrays;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Pure-Java execution runner for the jPSXdec engine.
 * Supports all 13 PS1 output formats (XA, XACD, SPU, VAG, SPUI, VAGI, STR, STRCD, STRV,
 * STR2, STR2CD, SBS, SBS2) as well as pure-Java XA->WAV extraction cleanly off the UI thread.
 */
public final class JpsxdecEngineRunner {

    public static final int STATUS_OK = 0;
    public static final int STATUS_ERR_ARGS = -1;
    public static final int STATUS_ERR_INPUT = -2;
    public static final int STATUS_ERR_OUTPUT = -3;
    public static final int STATUS_ERR_ENCODE = -4;
    public static final int STATUS_ERR_ALLOC = -5;
    public static final int STATUS_ERR_CANCELLED = -6;

    public static final int LOG_DEBUG = 0;
    public static final int LOG_INFO = 1;
    public static final int LOG_WARN = 2;
    public static final int LOG_ERROR = 3;

    private static final long PROGRESS_THROTTLE_MS = 80L;
    private static final int HD_FRAME_BUFFER_BYTES = 4 * 1024 * 1024;

    private final AtomicBoolean cancelFlag = new AtomicBoolean(false);

    public void requestCancel() {
        cancelFlag.set(true);
    }

    public void resetCancel() {
        cancelFlag.set(false);
    }

    public boolean isCancelled() {
        return cancelFlag.get();
    }

    public String getLibraryInfo() {
        return "jPSXdec Engine (Pure Java) • MDEC v2/v3 + XA/SPU ADPCM • Parallel FDCT";
    }

    public int encode(
            String inputPath,
            String outputPath,
            String formatName,
            boolean quiet,
            int fileNumber,
            int channelNumber,
            int cdSpeed,
            int channels,
            int frequency,
            int bitsPerSample,
            int interleave,
            int alignment,
            boolean loop,
            int videoWidth,
            int videoHeight,
            int videoFpsNum,
            int videoFpsDen,
            boolean ignoreAspectRatio,
            int videoQuality,
            int videoCodec,
            int strVideoId,
            boolean trailingAudio,
            int loopPointMs,
            boolean disableLoop,
            boolean noLeadingDummy,
            PsxAvEncCallback callback
    ) {
        return encode(
                inputPath,
                outputPath,
                formatName,
                quiet,
                fileNumber,
                channelNumber,
                cdSpeed,
                channels,
                frequency,
                bitsPerSample,
                interleave,
                alignment,
                loop,
                videoWidth,
                videoHeight,
                videoFpsNum,
                videoFpsDen,
                ignoreAspectRatio,
                videoQuality,
                videoCodec,
                strVideoId,
                trailingAudio,
                loopPointMs,
                disableLoop,
                noLeadingDummy,
                JpsxdecMdecEncoder.VIDEO_TUNE_BALANCED,
                0,
                callback
        );
    }

    public int encode(
            String inputPath,
            String outputPath,
            String formatName,
            boolean quiet,
            int fileNumber,
            int channelNumber,
            int cdSpeed,
            int channels,
            int frequency,
            int bitsPerSample,
            int interleave,
            int alignment,
            boolean loop,
            int videoWidth,
            int videoHeight,
            int videoFpsNum,
            int videoFpsDen,
            boolean ignoreAspectRatio,
            int videoQuality,
            int videoCodec,
            int strVideoId,
            boolean trailingAudio,
            int loopPointMs,
            boolean disableLoop,
            boolean noLeadingDummy,
            int videoTune,
            int maxThreads,
            PsxAvEncCallback callback
    ) {
        if (inputPath == null || inputPath.isEmpty() || outputPath == null || outputPath.isEmpty() || formatName == null) {
            emitLog(callback, LOG_ERROR, "Invalid arguments passed to jPSXdec engine.");
            return STATUS_ERR_ARGS;
        }
        if (isCancelled()) {
            return STATUS_ERR_CANCELLED;
        }

        final String fmt = formatName.toLowerCase(Locale.ROOT);
        final boolean isVideoFmt = fmt.startsWith("str") || fmt.startsWith("sbs");
        final boolean isXaAudio = fmt.equals("xa") || fmt.equals("xacd")
                || fmt.equals("str") || fmt.equals("strcd")
                || fmt.equals("str2") || fmt.equals("str2cd");

        final int effCdSpeed = (cdSpeed == 1 || cdSpeed == 2) ? cdSpeed : 2;
        final int effChannels = Math.max(1, channels);
        final int effBps = (bitsPerSample == 8) ? 8 : 4;
        final int effFreq = isXaAudio ? ((frequency == 18900) ? 18900 : 37800) : Math.max(4000, frequency);
        final int effFpsNum = Math.max(1, videoFpsNum);
        final int effFpsDen = Math.max(1, videoFpsDen);
        final int effInterleave = (interleave > 0) ? Math.max(16, (interleave + 15) & ~15) : 4096;
        final int effAlign = (alignment > 0) ? alignment : (fmt.startsWith("sbs") ? 2048 * 64 : 1);

        if (!quiet) {
            emitLog(callback, LOG_INFO,
                    "jPSXdec Pure-Java Engine starting: format=" + fmt + " (" + effChannels + "ch, " + effFreq + " Hz)");
        }

        try (JpsxdecMediaDecoder decoder = new JpsxdecMediaDecoder(
                inputPath,
                isVideoFmt,
                !fmt.equals("strv") && !fmt.equals("sbs") && !fmt.equals("sbs2"),
                videoWidth,
                videoHeight,
                effFpsNum,
                effFpsDen,
                ignoreAspectRatio,
                effChannels,
                effFreq
        )) {
            if (isVideoFmt && !decoder.hasVideoStream()) {
                emitLog(callback, LOG_ERROR, "No video stream found in input media.");
                return STATUS_ERR_INPUT;
            }
            if (!isVideoFmt && !decoder.hasAudioStream()) {
                emitLog(callback, LOG_ERROR, "No audio stream found in input media.");
                return STATUS_ERR_INPUT;
            }

            switch (fmt) {
                case "xa":
                case "xacd":
                    return encodeXa(decoder, outputPath, fmt.equals("xacd"), fileNumber, channelNumber, effChannels, effFreq, effBps, quiet, callback);
                case "spu":
                case "vag":
                    return encodeSpuMono(decoder, outputPath, fmt.equals("vag"), effFreq, effAlign, loop, loopPointMs, disableLoop, noLeadingDummy, quiet, callback);
                case "spui":
                case "vagi":
                    return encodeSpuInterleaved(decoder, outputPath, fmt.equals("vagi"), effChannels, effFreq, effInterleave, effAlign, loop, loopPointMs, disableLoop, noLeadingDummy, quiet, callback);
                case "sbs":
                case "sbs2":
                    return encodeSbs(decoder, outputPath, videoCodec, videoQuality, videoTune, maxThreads, effFpsNum, effFpsDen, fmt.equals("sbs2") ? HD_FRAME_BUFFER_BYTES : effAlign, fmt.equals("sbs2"), quiet, callback);
                case "str2":
                case "str2cd":
                    return encodeStr2(decoder, outputPath, fmt.equals("str2cd"), fileNumber, channelNumber, effCdSpeed, effChannels, effFreq, effBps, videoCodec, videoQuality, videoTune, maxThreads, strVideoId, effFpsNum, effFpsDen, trailingAudio, quiet, callback);
                case "str":
                case "strcd":
                case "strv":
                    return encodeStrStandard(decoder, outputPath, fmt, fileNumber, channelNumber, effCdSpeed, effChannels, effFreq, effBps, videoCodec, videoQuality, videoTune, maxThreads, strVideoId, effFpsNum, effFpsDen, trailingAudio, quiet, callback);
                default:
                    emitLog(callback, LOG_ERROR, "Unsupported format: " + formatName);
                    return STATUS_ERR_ARGS;
            }
        } catch (IOException e) {
            emitLog(callback, LOG_ERROR, "I/O error: " + e.getMessage());
            return STATUS_ERR_INPUT;
        } catch (Throwable t) {
            emitLog(callback, LOG_ERROR, "jPSXdec encode error: " + t.getMessage());
            return STATUS_ERR_ENCODE;
        }
    }

    private int encodeXa(
            JpsxdecMediaDecoder decoder,
            String outputPath,
            boolean isCd2352,
            int fileNumber,
            int channelNumber,
            int channels,
            int freq,
            int bps,
            boolean quiet,
            PsxAvEncCallback callback
    ) throws IOException {
        final int samplesPerSector = (bps == 4)
                ? JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_4BIT
                : JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_8BIT;
        final int sectorSize = isCd2352 ? JpsxdecCdSectorBuilder.SECTOR_SIZE_2352 : JpsxdecCdSectorBuilder.SECTOR_SIZE_2336;
        final int payloadOffset = isCd2352 ? 24 : 8;
        final int subheaderOffset = isCd2352 ? 16 : 0;
        final int submode = JpsxdecCdSectorBuilder.SUBMODE_AUDIO | JpsxdecCdSectorBuilder.SUBMODE_REALTIME | JpsxdecCdSectorBuilder.SUBMODE_FORM2;
        final int codingInfo = buildXaCodingInfo(channels == 2, freq, bps);

        final JpsxdecAdpcmEncoder.XaSectorEncoder xa = new JpsxdecAdpcmEncoder.XaSectorEncoder(channels == 2, bps);
        final JpsxdecCdSectorBuilder sectorBuilder = new JpsxdecCdSectorBuilder();
        final byte[] sector = new byte[2352];
        final short[] pcm = new short[samplesPerSector * channels];

        final long startMs = System.currentTimeMillis();
        final long durationUs = decoder.getDurationUs();
        long lastProgressMs = 0L;
        long bytesWritten = 0L;
        int sectorIdx = 0;

        try (OutputStream out = new BufferedOutputStream(new FileOutputStream(outputPath), 65536)) {
            while (!isCancelled()) {
                int avail = decoder.ensureAudioFrames(samplesPerSector);
                if (avail <= 0 && decoder.isAudioEndOfInput()) {
                    break;
                }
                int got = decoder.consumeAudioFrames(pcm, samplesPerSector, true);
                if (got <= 0 && decoder.isAudioEndOfInput()) {
                    break;
                }
                boolean isLast = decoder.isAudioEndOfInput();
                int sMode = isLast ? (submode | JpsxdecCdSectorBuilder.SUBMODE_EOF | JpsxdecCdSectorBuilder.SUBMODE_EOR) : submode;

                if (isCd2352) {
                    JpsxdecCdSectorBuilder.initMode2RawHeader(sector, sectorIdx, fileNumber, channelNumber, sMode, codingInfo);
                } else {
                    Arrays.fill(sector, 0, sectorSize, (byte) 0);
                    JpsxdecCdSectorBuilder.writeXaSubheader(sector, 0, fileNumber, channelNumber, sMode, codingInfo);
                }
                xa.encodeSector(pcm, sector, payloadOffset);
                if (isCd2352) {
                    sectorBuilder.rebuildErrorCorrection(sector, 2);
                }
                out.write(sector, 0, sectorSize);
                bytesWritten += sectorSize;
                sectorIdx++;

                long now = System.currentTimeMillis();
                if (now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    long ptsUs = ((long) sectorIdx * samplesPerSector * 1_000_000L) / freq;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    double speed = (ptsUs / 1_000_000.0) / elapsedS;
                    float pct = (durationUs > 0) ? Math.min(99.5f, (float) (ptsUs * 100.0 / durationUs)) : 0f;
                    emitProgress(callback, sectorIdx, -1L, ptsUs, durationUs, bytesWritten, pct, 0.0, speed);
                }
            }
        }

        if (isCancelled()) return STATUS_ERR_CANCELLED;
        long totalPtsUs = ((long) sectorIdx * samplesPerSector * 1_000_000L) / freq;
        double elapsedS = Math.max(0.001, (System.currentTimeMillis() - startMs) / 1000.0);
        emitProgress(callback, sectorIdx, sectorIdx, totalPtsUs, durationUs, bytesWritten, 100f, 0.0, (totalPtsUs / 1_000_000.0) / elapsedS);
        if (!quiet) {
            emitLog(callback, LOG_INFO, "Finished XA encode: " + sectorIdx + " sectors (" + bytesWritten + " bytes)");
        }
        return STATUS_OK;
    }

    private int encodeSpuMono(
            JpsxdecMediaDecoder decoder,
            String outputPath,
            boolean isVag,
            int freq,
            int alignment,
            boolean loop,
            int loopPointMs,
            boolean disableLoop,
            boolean noLeadingDummy,
            boolean quiet,
            PsxAvEncCallback callback
    ) throws IOException {
        final int spb = JpsxdecAdpcmEncoder.SAMPLES_PER_SOUND_UNIT;
        final boolean enableLoop = !disableLoop && (loop || loopPointMs >= 0);
        final int loopStartBlock = (enableLoop && loopPointMs >= 0)
                ? (int) (((long) loopPointMs * freq) / (1000L * spb)) + (noLeadingDummy ? 0 : 1)
                : (enableLoop ? (noLeadingDummy ? 0 : 1) : -1);

        final JpsxdecAdpcmEncoder.SpuBlockEncoder spu = new JpsxdecAdpcmEncoder.SpuBlockEncoder(1);
        final short[] pcm = new short[spb];
        final byte[] block = new byte[16];

        final long startMs = System.currentTimeMillis();
        final long durationUs = decoder.getDurationUs();
        long lastProgressMs = 0L;
        long bytesWritten = 0L;
        int blockCount = 0;

        try (RandomAccessFile raf = new RandomAccessFile(outputPath, "rw")) {
            raf.setLength(0);
            if (isVag) {
                raf.write(new byte[48]);
                bytesWritten += 48;
            }
            if (!noLeadingDummy) {
                Arrays.fill(block, (byte) 0);
                if (enableLoop && loopStartBlock == 0) {
                    block[1] = JpsxdecAdpcmEncoder.SPU_FLAG_LOOP_START;
                }
                raf.write(block);
                bytesWritten += 16;
                blockCount++;
            }

            while (!isCancelled()) {
                int avail = decoder.ensureAudioFrames(spb);
                if (avail <= 0 && decoder.isAudioEndOfInput()) {
                    break;
                }
                int got = decoder.consumeAudioFrames(pcm, spb, true);
                if (got <= 0 && decoder.isAudioEndOfInput()) {
                    break;
                }
                boolean isLast = decoder.isAudioEndOfInput();
                int flags = 0;
                if (enableLoop && blockCount == loopStartBlock) {
                    flags |= JpsxdecAdpcmEncoder.SPU_FLAG_LOOP_START;
                }
                if (isLast) {
                    flags |= enableLoop ? JpsxdecAdpcmEncoder.SPU_FLAG_LOOP_REPEAT : JpsxdecAdpcmEncoder.SPU_FLAG_LOOP_END;
                }
                spu.encodeSoundUnitChannel(0, pcm, flags, block, 0);
                raf.write(block);
                bytesWritten += 16;
                blockCount++;

                long now = System.currentTimeMillis();
                if (now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    long ptsUs = ((long) blockCount * spb * 1_000_000L) / freq;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    float pct = (durationUs > 0) ? Math.min(99.5f, (float) (ptsUs * 100.0 / durationUs)) : 0f;
                    emitProgress(callback, blockCount, -1L, ptsUs, durationUs, bytesWritten, pct, 0.0, (ptsUs / 1_000_000.0) / elapsedS);
                }
            }

            if (isCancelled()) return STATUS_ERR_CANCELLED;

            if (!enableLoop) {
                Arrays.fill(block, (byte) 0);
                block[1] = 0x07; // SPU trap end block
                raf.write(block);
                bytesWritten += 16;
                blockCount++;
            }

            if (alignment > 1) {
                int overflow = (blockCount * 16) % alignment;
                if (overflow != 0) {
                    int pad = alignment - overflow;
                    raf.write(new byte[pad]);
                    bytesWritten += pad;
                }
            }

            if (isVag) {
                byte[] vagHdr = new byte[48];
                String baseName = new File(outputPath).getName();
                JpsxdecAdpcmEncoder.SpuBlockEncoder.writeVagHeader(vagHdr, blockCount * 16, freq, baseName);
                raf.seek(0);
                raf.write(vagHdr);
            }
        }

        long totalPtsUs = ((long) blockCount * spb * 1_000_000L) / freq;
        double elapsedS = Math.max(0.001, (System.currentTimeMillis() - startMs) / 1000.0);
        emitProgress(callback, blockCount, blockCount, totalPtsUs, durationUs, bytesWritten, 100f, 0.0, (totalPtsUs / 1_000_000.0) / elapsedS);
        if (!quiet) {
            emitLog(callback, LOG_INFO, "Finished SPU/VAG encode: " + blockCount + " blocks (" + bytesWritten + " bytes)");
        }
        return STATUS_OK;
    }

    private int encodeSpuInterleaved(
            JpsxdecMediaDecoder decoder,
            String outputPath,
            boolean isVagi,
            int channels,
            int freq,
            int interleave,
            int alignment,
            boolean loop,
            int loopPointMs,
            boolean disableLoop,
            boolean noLeadingDummy,
            boolean quiet,
            PsxAvEncCallback callback
    ) throws IOException {
        final int spb = JpsxdecAdpcmEncoder.SAMPLES_PER_SOUND_UNIT;
        final int blocksPerChunk = Math.max(1, interleave / 16);
        final int samplesPerChunk = blocksPerChunk * spb;
        int chunkSize = interleave * channels + alignment - 1;
        chunkSize -= (chunkSize % alignment);
        int headerSize = 48 + alignment - 1;
        headerSize -= (headerSize % alignment);

        final boolean enableLoop = !disableLoop && (loop || loopPointMs >= 0);
        final JpsxdecAdpcmEncoder.SpuBlockEncoder spu = new JpsxdecAdpcmEncoder.SpuBlockEncoder(channels);
        final short[] unitPcm = new short[spb * channels];
        final byte[] chunkBuf = new byte[chunkSize];

        final long startMs = System.currentTimeMillis();
        final long durationUs = decoder.getDurationUs();
        long lastProgressMs = 0L;
        long bytesWritten = 0L;
        int chunkCount = 0;

        try (RandomAccessFile raf = new RandomAccessFile(outputPath, "rw")) {
            raf.setLength(0);
            if (isVagi) {
                raf.write(new byte[headerSize]);
                bytesWritten += headerSize;
            }

            while (!isCancelled()) {
                int avail = decoder.ensureAudioFrames(samplesPerChunk);
                if (avail <= 0 && decoder.isAudioEndOfInput()) {
                    break;
                }

                Arrays.fill(chunkBuf, (byte) 0);
                int startBlock = (chunkCount == 0 && !noLeadingDummy) ? 1 : 0;
                for (int b = startBlock; b < blocksPerChunk; b++) {
                    decoder.ensureAudioFrames(spb);
                    boolean hadAudio = decoder.getBufferedAudioSampleFrames() > 0;
                    decoder.consumeAudioFrames(unitPcm, spb, true);
                    boolean isLastBlock = (b == blocksPerChunk - 1) || (!hadAudio && decoder.isAudioEndOfInput());
                    boolean isFinalChunk = decoder.isAudioEndOfInput();
                    int flags = 0;
                    if (isFinalChunk && isLastBlock) {
                        flags = enableLoop ? JpsxdecAdpcmEncoder.SPU_FLAG_LOOP_REPEAT : 0x07;
                    }
                    for (int ch = 0; ch < channels; ch++) {
                        int chOff = ch * interleave + b * 16;
                        if (isFinalChunk && isLastBlock && !enableLoop) {
                            chunkBuf[chOff + 1] = 0x07;
                        } else {
                            spu.encodeSoundUnitChannel(ch, unitPcm, flags, chunkBuf, chOff);
                        }
                    }
                    if (!hadAudio && decoder.isAudioEndOfInput()) {
                        break;
                    }
                }

                raf.write(chunkBuf);
                bytesWritten += chunkSize;
                chunkCount++;

                long now = System.currentTimeMillis();
                if (now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    long ptsUs = ((long) chunkCount * samplesPerChunk * 1_000_000L) / freq;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    float pct = (durationUs > 0) ? Math.min(99.5f, (float) (ptsUs * 100.0 / durationUs)) : 0f;
                    emitProgress(callback, chunkCount, -1L, ptsUs, durationUs, bytesWritten, pct, 0.0, (ptsUs / 1_000_000.0) / elapsedS);
                }
            }

            if (isCancelled()) return STATUS_ERR_CANCELLED;

            if (isVagi) {
                byte[] hdr = new byte[headerSize];
                String baseName = new File(outputPath).getName();
                JpsxdecAdpcmEncoder.SpuBlockEncoder.writeVagiHeader(hdr, chunkCount * interleave, freq, interleave, channels, baseName);
                raf.seek(0);
                raf.write(hdr);
            }
        }

        long totalPtsUs = ((long) chunkCount * samplesPerChunk * 1_000_000L) / freq;
        double elapsedS = Math.max(0.001, (System.currentTimeMillis() - startMs) / 1000.0);
        emitProgress(callback, chunkCount, chunkCount, totalPtsUs, durationUs, bytesWritten, 100f, 0.0, (totalPtsUs / 1_000_000.0) / elapsedS);
        if (!quiet) {
            emitLog(callback, LOG_INFO, "Finished interleaved SPU/VAGi encode: " + chunkCount + " chunks (" + bytesWritten + " bytes)");
        }
        return STATUS_OK;
    }

    private int encodeSbs(
            JpsxdecMediaDecoder decoder,
            String outputPath,
            int videoCodec,
            int videoQuality,
            int videoTune,
            int maxThreads,
            int fpsNum,
            int fpsDen,
            int alignment,
            boolean isSbs2,
            boolean quiet,
            PsxAvEncCallback callback
    ) throws IOException {
        final int w = decoder.getVideoWidth();
        final int h = decoder.getVideoHeight();
        final byte[] y = new byte[w * h];
        final byte[] cb = new byte[(w >> 1) * (h >> 1)];
        final byte[] cr = new byte[(w >> 1) * (h >> 1)];

        final long startMs = System.currentTimeMillis();
        final long durationUs = decoder.getDurationUs();
        final long estTotalFrames = (durationUs > 0) ? Math.max(1L, (durationUs * fpsNum) / (1_000_000L * fpsDen)) : -1L;
        long lastProgressMs = 0L;
        long bytesWritten = 0L;
        int frameCount = 0;

        try (JpsxdecMdecEncoder mdec = new JpsxdecMdecEncoder(videoCodec, w, h, videoQuality, videoTune, maxThreads);
             OutputStream out = new BufferedOutputStream(new FileOutputStream(outputPath), 65536)) {
            mdec.setFrameMaxSize(alignment);

            while (!isCancelled() && decoder.readNextVideoFrame(y, cb, cr)) {
                if (!mdec.encodeFrameBs(y, cb, cr)) {
                    emitLog(callback, LOG_ERROR, "SBS frame " + (frameCount + 1) + " exceeded max frame budget.");
                    return STATUS_ERR_ENCODE;
                }
                int writeSize = isSbs2 ? mdec.getBytesUsed() : alignment;
                out.write(mdec.getFrameOutputBuffer(), 0, writeSize);
                bytesWritten += writeSize;
                frameCount++;

                long now = System.currentTimeMillis();
                if (now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    long ptsUs = ((long) frameCount * fpsDen * 1_000_000L) / fpsNum;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    float pct = (estTotalFrames > 0) ? Math.min(99.5f, (float) (frameCount * 100.0 / estTotalFrames)) : 0f;
                    emitProgress(callback, frameCount, estTotalFrames, ptsUs, durationUs, bytesWritten, pct, mdec.getAverageQuantScale(), (ptsUs / 1_000_000.0) / elapsedS);
                }
            }
        }

        if (isCancelled()) return STATUS_ERR_CANCELLED;
        long totalPtsUs = ((long) frameCount * fpsDen * 1_000_000L) / fpsNum;
        double elapsedS = Math.max(0.001, (System.currentTimeMillis() - startMs) / 1000.0);
        emitProgress(callback, frameCount, frameCount, totalPtsUs, durationUs, bytesWritten, 100f, 0.0, (totalPtsUs / 1_000_000.0) / elapsedS);
        if (!quiet) {
            emitLog(callback, LOG_INFO, "Finished SBS encode: " + frameCount + " frames (" + bytesWritten + " bytes)");
        }
        return STATUS_OK;
    }

    private int encodeStrStandard(
            JpsxdecMediaDecoder decoder,
            String outputPath,
            String fmt,
            int fileNumber,
            int channelNumber,
            int cdSpeed,
            int channels,
            int freq,
            int bps,
            int videoCodec,
            int videoQuality,
            int videoTune,
            int maxThreads,
            int strVideoId,
            int fpsNum,
            int fpsDen,
            boolean trailingAudio,
            boolean quiet,
            PsxAvEncCallback callback
    ) throws IOException {
        final boolean isStrV = fmt.equals("strv");
        final boolean isCd2352 = fmt.equals("strcd");
        final int strFormatCode = isStrV
                ? JpsxdecMdecEncoder.FORMAT_STRV
                : (isCd2352 ? JpsxdecMdecEncoder.FORMAT_STRCD : JpsxdecMdecEncoder.FORMAT_STR);
        final int sectorSize = isStrV
                ? JpsxdecCdSectorBuilder.SECTOR_SIZE_2048
                : (isCd2352 ? JpsxdecCdSectorBuilder.SECTOR_SIZE_2352 : JpsxdecCdSectorBuilder.SECTOR_SIZE_2336);

        final boolean hasAudio = decoder.hasAudioStream() && !isStrV;
        final int xaBaseInterleave = getXaBaseInterleave(channels == 2, freq, bps);
        final int interleave = hasAudio ? (xaBaseInterleave * cdSpeed) : 1;
        final int videoSectorsPerBlock = hasAudio ? (interleave - 1) : 1;
        final int samplesPerAudioSector = hasAudio
                ? ((bps == 4) ? JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_4BIT : JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_8BIT)
                : 0;
        final int xaCodingInfo = buildXaCodingInfo(channels == 2, freq, bps);

        if (!quiet && hasAudio) {
            emitLog(callback, LOG_INFO, String.format(Locale.US,
                    "jPSXdec Interleave: 1/%d audio, %d/%d video (CD %dx)", interleave, videoSectorsPerBlock, interleave, cdSpeed));
        }

        final int w = decoder.getVideoWidth();
        final int h = decoder.getVideoHeight();
        final byte[] y = new byte[w * h];
        final byte[] cb = new byte[(w >> 1) * (h >> 1)];
        final byte[] cr = new byte[(w >> 1) * (h >> 1)];
        final byte[] heldLastY = new byte[y.length];
        final byte[] heldLastCb = new byte[cb.length];
        final byte[] heldLastCr = new byte[cr.length];
        final boolean[] hasHeldLast = { false };
        final boolean[] videoEos = { false };

        final JpsxdecMdecEncoder.FrameProvider provider = (outY, outCb, outCr) -> {
            if (videoEos[0]) {
                return false;
            }
            if (decoder.readNextVideoFrame(outY, outCb, outCr)) {
                System.arraycopy(outY, 0, heldLastY, 0, outY.length);
                System.arraycopy(outCb, 0, heldLastCb, 0, outCb.length);
                System.arraycopy(outCr, 0, heldLastCr, 0, outCr.length);
                hasHeldLast[0] = true;
                return true;
            }
            videoEos[0] = true;
            return false;
        };

        final JpsxdecAdpcmEncoder.XaSectorEncoder xa = hasAudio ? new JpsxdecAdpcmEncoder.XaSectorEncoder(channels == 2, bps) : null;
        final short[] pcm = hasAudio ? new short[samplesPerAudioSector * channels] : null;
        final byte[] sector = new byte[2352];
        final JpsxdecCdSectorBuilder sectorBuilder = new JpsxdecCdSectorBuilder();

        final long startMs = System.currentTimeMillis();
        final long durationUs = decoder.getDurationUs();
        final long estTotalFrames = (durationUs > 0) ? Math.max(1L, (durationUs * fpsNum) / (1_000_000L * fpsDen)) : -1L;
        long lastProgressMs = 0L;
        long bytesWritten = 0L;
        int sectorCount = 0;

        try (JpsxdecMdecEncoder mdec = new JpsxdecMdecEncoder(videoCodec, w, h, videoQuality, videoTune, maxThreads);
             OutputStream out = new BufferedOutputStream(new FileOutputStream(outputPath), 65536)) {

            mdec.frameBlockBaseOverflow = (75 * cdSpeed) * videoSectorsPerBlock * fpsDen;
            mdec.frameBlockOverflowDen = interleave * fpsNum;
            double budgetSectors = (double) mdec.frameBlockBaseOverflow / (double) mdec.frameBlockOverflowDen;
            mdec.setFrameMaxSize(Math.max(1, (int) Math.ceil(budgetSectors)) * 2016);
            mdec.resetFrameStateForStream();

            while (!isCancelled()) {
                if (hasAudio) {
                    decoder.ensureAudioFrames(samplesPerAudioSector);
                }

                boolean isVideoSector;
                if (!hasAudio) {
                    isVideoSector = true;
                } else if (trailingAudio) {
                    isVideoSector = (sectorCount % interleave) < videoSectorsPerBlock;
                } else {
                    isVideoSector = (sectorCount % interleave) > 0;
                }

                if (isVideoSector) {
                    int submode = JpsxdecCdSectorBuilder.SUBMODE_DATA | JpsxdecCdSectorBuilder.SUBMODE_REALTIME;
                    if (isCd2352) {
                        JpsxdecCdSectorBuilder.initMode2RawHeader(sector, sectorCount, fileNumber, channelNumber, submode, 0);
                    } else {
                        Arrays.fill(sector, 0, sectorSize, (byte) 0);
                        if (!isStrV) {
                            JpsxdecCdSectorBuilder.writeXaSubheader(sector, 0, fileNumber, channelNumber, submode, 0);
                        }
                    }

                    int used = mdec.encodeSectorStr(strFormatCode, strVideoId, provider, y, cb, cr, sector);
                    if (used < 0) {
                        if (videoEos[0]) {
                            break;
                        }
                        emitLog(callback, LOG_ERROR, String.format(Locale.US,
                                "Frame %d at %dx%d exceeds CD sector budget even at q63 (try lower resolution or STR2CD)",
                                mdec.getFrameIndex(), w, h));
                        return STATUS_ERR_ENCODE;
                    }

                    if (isCd2352) {
                        sectorBuilder.rebuildErrorCorrection(sector, 1);
                    }
                } else {
                    decoder.consumeAudioFrames(pcm, samplesPerAudioSector, true);
                    int submode = JpsxdecCdSectorBuilder.SUBMODE_AUDIO | JpsxdecCdSectorBuilder.SUBMODE_REALTIME | JpsxdecCdSectorBuilder.SUBMODE_FORM2;
                    if (decoder.isAudioEndOfInput() && videoEos[0]) {
                        submode |= JpsxdecCdSectorBuilder.SUBMODE_EOF | JpsxdecCdSectorBuilder.SUBMODE_EOR;
                    }
                    int subHdrOff = isCd2352 ? 16 : 0;
                    int payOff = isCd2352 ? 24 : 8;
                    if (isCd2352) {
                        JpsxdecCdSectorBuilder.initMode2RawHeader(sector, sectorCount, fileNumber, channelNumber, submode, xaCodingInfo);
                    } else {
                        Arrays.fill(sector, 0, sectorSize, (byte) 0);
                        JpsxdecCdSectorBuilder.writeXaSubheader(sector, subHdrOff, fileNumber, channelNumber, submode, xaCodingInfo);
                    }
                    xa.encodeSector(pcm, sector, payOff);
                    if (isCd2352) {
                        sectorBuilder.rebuildErrorCorrection(sector, 2);
                    }
                }

                out.write(sector, 0, sectorSize);
                bytesWritten += sectorSize;
                sectorCount++;

                int fi = mdec.getFrameIndex();
                long now = System.currentTimeMillis();
                if (fi > 0 && now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    long ptsUs = ((long) fi * fpsDen * 1_000_000L) / fpsNum;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    float pct = (estTotalFrames > 0) ? Math.min(99.5f, (float) (fi * 100.0 / estTotalFrames)) : 0f;
                    emitProgress(callback, fi, estTotalFrames, ptsUs, durationUs, bytesWritten, pct, mdec.getAverageQuantScale(), (ptsUs / 1_000_000.0) / elapsedS);
                }
            }

            if (isCancelled()) return STATUS_ERR_CANCELLED;
            int totalFrames = mdec.getFrameIndex();
            long totalPtsUs = ((long) totalFrames * fpsDen * 1_000_000L) / fpsNum;
            double elapsedS = Math.max(0.001, (System.currentTimeMillis() - startMs) / 1000.0);
            emitProgress(callback, totalFrames, totalFrames, totalPtsUs, durationUs, bytesWritten, 100f, mdec.getAverageQuantScale(), (totalPtsUs / 1_000_000.0) / elapsedS);
            if (!quiet) {
                emitLog(callback, LOG_INFO, String.format(Locale.US,
                        "Finished %s encode: %d frames, %d sectors (avg q=%.2f)", fmt.toUpperCase(Locale.US), totalFrames, sectorCount, mdec.getAverageQuantScale()));
            }
        }

        return STATUS_OK;
    }

    private int encodeStr2(
            JpsxdecMediaDecoder decoder,
            String outputPath,
            boolean isCd2352,
            int fileNumber,
            int channelNumber,
            int cdSpeed,
            int channels,
            int freq,
            int bps,
            int videoCodec,
            int videoQuality,
            int videoTune,
            int maxThreads,
            int strVideoId,
            int fpsNum,
            int fpsDen,
            boolean trailingAudio,
            boolean quiet,
            PsxAvEncCallback callback
    ) throws IOException {
        final int sectorSize = isCd2352 ? JpsxdecCdSectorBuilder.SECTOR_SIZE_2352 : JpsxdecCdSectorBuilder.SECTOR_SIZE_2336;
        final boolean hasAudio = decoder.hasAudioStream();
        final int xaBaseInterleave = getXaBaseInterleave(channels == 2, freq, bps);
        final int interleave = hasAudio ? (xaBaseInterleave * cdSpeed) : 1;
        final int videoSectorsPerBlock = hasAudio ? (interleave - 1) : 1;
        final int samplesPerAudioSector = hasAudio
                ? ((bps == 4) ? JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_4BIT : JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_8BIT)
                : 0;
        final int xaCodingInfo = buildXaCodingInfo(channels == 2, freq, bps);

        final int w = decoder.getVideoWidth();
        final int h = decoder.getVideoHeight();
        final byte[] y = new byte[w * h];
        final byte[] cb = new byte[(w >> 1) * (h >> 1)];
        final byte[] cr = new byte[(w >> 1) * (h >> 1)];

        final JpsxdecAdpcmEncoder.XaSectorEncoder xa = hasAudio ? new JpsxdecAdpcmEncoder.XaSectorEncoder(channels == 2, bps) : null;
        final short[] pcm = hasAudio ? new short[samplesPerAudioSector * channels] : null;
        final byte[] sector = new byte[2352];
        final byte[] mdecHdr8 = new byte[8];
        final JpsxdecCdSectorBuilder sectorBuilder = new JpsxdecCdSectorBuilder();

        final long startMs = System.currentTimeMillis();
        final long durationUs = decoder.getDurationUs();
        final long estTotalFrames = (durationUs > 0) ? Math.max(1L, (durationUs * fpsNum) / (1_000_000L * fpsDen)) : -1L;
        long lastProgressMs = 0L;
        long bytesWritten = 0L;
        int sectorCount = 0;
        int frameIndex = 0;
        int frameDataOffset = 0;
        int frameBytesUsed = 0;
        boolean videoEos = false;

        try (JpsxdecMdecEncoder mdec = new JpsxdecMdecEncoder(videoCodec, w, h, videoQuality, videoTune, maxThreads);
             OutputStream out = new BufferedOutputStream(new FileOutputStream(outputPath), 65536)) {
            mdec.setFrameMaxSize(HD_FRAME_BUFFER_BYTES);

            while (!isCancelled()) {
                if (hasAudio) {
                    decoder.ensureAudioFrames(samplesPerAudioSector);
                }

                boolean haveUnfinishedFrame = (frameDataOffset < frameBytesUsed);
                if (!haveUnfinishedFrame && videoEos) {
                    break;
                }

                boolean isVideoSector;
                if (!hasAudio) {
                    isVideoSector = true;
                } else if (trailingAudio) {
                    isVideoSector = (sectorCount % interleave) < videoSectorsPerBlock;
                } else {
                    isVideoSector = (sectorCount % interleave) > 0;
                }

                if (isVideoSector) {
                    if (!haveUnfinishedFrame) {
                        if (!decoder.readNextVideoFrame(y, cb, cr)) {
                            videoEos = true;
                            break;
                        }
                        frameIndex++;
                        if (!mdec.encodeFrameBs(y, cb, cr)) {
                            emitLog(callback, LOG_ERROR, "Failed encoding whole-frame MDEC frame " + frameIndex);
                            return STATUS_ERR_ENCODE;
                        }
                        frameBytesUsed = mdec.getBytesUsed();
                        frameDataOffset = 0;
                        System.arraycopy(mdec.getFrameOutputBuffer(), 0, mdecHdr8, 0, 8);
                    }

                    int submode = JpsxdecCdSectorBuilder.SUBMODE_DATA | JpsxdecCdSectorBuilder.SUBMODE_REALTIME;
                    int hdrOffset = isCd2352 ? 24 : 8;
                    if (isCd2352) {
                        JpsxdecCdSectorBuilder.initMode2RawHeader(sector, sectorCount, fileNumber, channelNumber, submode, 0);
                    } else {
                        Arrays.fill(sector, 0, sectorSize, (byte) 0);
                        JpsxdecCdSectorBuilder.writeXaSubheader(sector, 0, fileNumber, channelNumber, submode, 0);
                    }

                    int chunkIndex = frameDataOffset / 2016;
                    int chunkCount = (frameBytesUsed + 2015) / 2016;
                    JpsxdecCdSectorBuilder.writeStrVideoSectorHeader(
                            sector, hdrOffset, strVideoId, chunkIndex, chunkCount, frameIndex, frameBytesUsed, w, h, mdecHdr8);

                    int copyLen = Math.min(2016, Math.max(0, frameBytesUsed - frameDataOffset));
                    if (copyLen > 0) {
                        System.arraycopy(mdec.getFrameOutputBuffer(), frameDataOffset, sector, hdrOffset + 0x20, copyLen);
                    }
                    if (copyLen < 2016) {
                        Arrays.fill(sector, hdrOffset + 0x20 + copyLen, hdrOffset + 0x20 + 2016, (byte) 0);
                    }
                    frameDataOffset += copyLen;

                    if (isCd2352) {
                        sectorBuilder.rebuildErrorCorrection(sector, 1);
                    }
                } else {
                    decoder.consumeAudioFrames(pcm, samplesPerAudioSector, true);
                    int submode = JpsxdecCdSectorBuilder.SUBMODE_AUDIO | JpsxdecCdSectorBuilder.SUBMODE_REALTIME | JpsxdecCdSectorBuilder.SUBMODE_FORM2;
                    if (decoder.isAudioEndOfInput() && (frameDataOffset >= frameBytesUsed) && videoEos) {
                        submode |= JpsxdecCdSectorBuilder.SUBMODE_EOF | JpsxdecCdSectorBuilder.SUBMODE_EOR;
                    }
                    if (isCd2352) {
                        JpsxdecCdSectorBuilder.initMode2RawHeader(sector, sectorCount, fileNumber, channelNumber, submode, xaCodingInfo);
                        xa.encodeSector(pcm, sector, 24);
                        sectorBuilder.rebuildErrorCorrection(sector, 2);
                    } else {
                        Arrays.fill(sector, 0, sectorSize, (byte) 0);
                        JpsxdecCdSectorBuilder.writeXaSubheader(sector, 0, fileNumber, channelNumber, submode, xaCodingInfo);
                        xa.encodeSector(pcm, sector, 8);
                    }
                }

                out.write(sector, 0, sectorSize);
                bytesWritten += sectorSize;
                sectorCount++;

                long now = System.currentTimeMillis();
                if (frameIndex > 0 && now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    long ptsUs = ((long) frameIndex * fpsDen * 1_000_000L) / fpsNum;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    float pct = (estTotalFrames > 0) ? Math.min(99.5f, (float) (frameIndex * 100.0 / estTotalFrames)) : 0f;
                    emitProgress(callback, frameIndex, estTotalFrames, ptsUs, durationUs, bytesWritten, pct, mdec.getAverageQuantScale(), (ptsUs / 1_000_000.0) / elapsedS);
                }
            }

            if (isCancelled()) return STATUS_ERR_CANCELLED;
            long totalPtsUs = ((long) frameIndex * fpsDen * 1_000_000L) / fpsNum;
            double elapsedS = Math.max(0.001, (System.currentTimeMillis() - startMs) / 1000.0);
            emitProgress(callback, frameIndex, frameIndex, totalPtsUs, durationUs, bytesWritten, 100f, mdec.getAverageQuantScale(), (totalPtsUs / 1_000_000.0) / elapsedS);
            if (!quiet) {
                emitLog(callback, LOG_INFO, String.format(Locale.US,
                        "Finished %s whole-frame encode: %d frames, %d sectors", isCd2352 ? "STR2CD" : "STR2", frameIndex, sectorCount));
            }
        }

        return STATUS_OK;
    }

    /**
     * Pure-Java XA-ADPCM to PCM WAV decoder for IPsxAvEncBridge compatibility when jPSXdec engine is selected.
     */
    public int convertXaToWav(
            String inputPath,
            String outputPath,
            int targetFileNum,
            int targetChannelNum,
            PsxAvEncCallback callback
    ) {
        if (inputPath == null || outputPath == null) return STATUS_ERR_ARGS;
        File inFile = new File(inputPath);
        if (!inFile.exists() || inFile.length() < 2336) {
            emitLog(callback, LOG_ERROR, "Invalid XA input file: " + inputPath);
            return STATUS_ERR_INPUT;
        }

        final long fileLen = inFile.length();
        final boolean is2352 = (fileLen % 2352L == 0L);
        final int sectorSize = is2352 ? 2352 : 2336;
        final int subHdrOff = is2352 ? 16 : 0;
        final int payOff = is2352 ? 24 : 8;
        final long totalSectors = fileLen / sectorSize;

        double prev1L = 0.0, prev2L = 0.0;
        double prev1R = 0.0, prev2R = 0.0;
        int outSampleRate = 37800;
        int outChannels = 2;
        long pcmDataBytes = 0L;
        long sectorIdx = 0L;
        long startMs = System.currentTimeMillis();
        long lastProgressMs = 0L;

        final byte[] sector = new byte[2352];
        final int[] params = new int[8];

        try (java.io.InputStream in = new java.io.BufferedInputStream(new java.io.FileInputStream(inFile), 65536);
             RandomAccessFile raf = new RandomAccessFile(outputPath, "rw")) {
            raf.setLength(0);
            raf.write(new byte[44]); // WAV header placeholder

            final byte[] pcmChunk = new byte[JpsxdecAdpcmEncoder.XA_SAMPLES_PER_SECTOR_4BIT * 4];

            while (!isCancelled()) {
                int read = 0;
                while (read < sectorSize) {
                    int n = in.read(sector, read, sectorSize - read);
                    if (n < 0) break;
                    read += n;
                }
                if (read < sectorSize) break;
                sectorIdx++;

                int fileNo = sector[subHdrOff] & 0xFF;
                int chanNo = sector[subHdrOff + 1] & 0x1F;
                int submode = sector[subHdrOff + 2] & 0xFF;
                int coding = sector[subHdrOff + 3] & 0xFF;

                boolean isAudio = (submode & JpsxdecCdSectorBuilder.SUBMODE_AUDIO) != 0;
                boolean matchesFile = (targetFileNum < 0) || (fileNo == targetFileNum);
                boolean matchesChan = (targetChannelNum < 0) || (chanNo == targetChannelNum);
                if (!isAudio || !matchesFile || !matchesChan) {
                    continue;
                }

                boolean stereo = (coding & 0x01) != 0;
                boolean halfRate = (coding & 0x04) != 0;
                boolean is8Bit = (coding & 0x10) != 0;
                outChannels = stereo ? 2 : 1;
                outSampleRate = halfRate ? 18900 : 37800;

                int pcmOutPos = 0;
                int src = payOff;
                for (int sg = 0; sg < JpsxdecAdpcmEncoder.XA_SOUND_GROUPS_PER_SECTOR; sg++) {
                    for (int i = 0; i < 4; i++) params[i] = sector[src + i] & 0xFF;
                    for (int i = 0; i < 4; i++) params[i + 4] = sector[src + 8 + i] & 0xFF;
                    int dataOff = src + 16;

                    if (!is8Bit) {
                        for (int su = 0; su < 8; su += stereo ? 2 : 1) {
                            int pairCol = su >> 1;
                            int pL = params[su];
                            int shiftL = pL & 0x0F;
                            int filtL = (pL >>> 4) & 0x03;
                            double k0L = JpsxdecTables.XA_K0[filtL];
                            double k1L = JpsxdecTables.XA_K1[filtL];

                            if (stereo) {
                                int pR = params[su + 1];
                                int shiftR = pR & 0x0F;
                                int filtR = (pR >>> 4) & 0x03;
                                double k0R = JpsxdecTables.XA_K0[filtR];
                                double k1R = JpsxdecTables.XA_K1[filtR];

                                for (int s = 0; s < 28; s++) {
                                    int b = sector[dataOff + s * 4 + pairCol] & 0xFF;
                                    int nibL = ((b & 0x0F) << 28) >> 28;
                                    int nibR = ((b >> 4) << 28) >> 28;
                                    double decL = (nibL << (12 - shiftL)) + k0L * prev1L + k1L * prev2L;
                                    double decR = (nibR << (12 - shiftR)) + k0R * prev1R + k1R * prev2R;
                                    prev2L = prev1L; prev1L = decL;
                                    prev2R = prev1R; prev1R = decR;
                                    short sL = clampPcm(Math.round(decL));
                                    short sR = clampPcm(Math.round(decR));
                                    pcmChunk[pcmOutPos++] = (byte) (sL & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) ((sL >>> 8) & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) (sR & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) ((sR >>> 8) & 0xFF);
                                }
                            } else {
                                boolean topNibble = (su & 1) != 0;
                                for (int s = 0; s < 28; s++) {
                                    int b = sector[dataOff + s * 4 + pairCol] & 0xFF;
                                    int raw = topNibble ? (b >> 4) : (b & 0x0F);
                                    int nib = (raw << 28) >> 28;
                                    double dec = (nib << (12 - shiftL)) + k0L * prev1L + k1L * prev2L;
                                    prev2L = prev1L; prev1L = dec;
                                    short sL = clampPcm(Math.round(dec));
                                    pcmChunk[pcmOutPos++] = (byte) (sL & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) ((sL >>> 8) & 0xFF);
                                }
                            }
                        }
                    } else {
                        for (int su = 0; su < 4; su += stereo ? 2 : 1) {
                            int pL = params[su];
                            int shiftL = pL & 0x0F;
                            int filtL = (pL >>> 4) & 0x03;
                            double k0L = JpsxdecTables.XA_K0[filtL];
                            double k1L = JpsxdecTables.XA_K1[filtL];
                            if (stereo) {
                                int pR = params[su + 1];
                                int shiftR = pR & 0x0F;
                                int filtR = (pR >>> 4) & 0x03;
                                double k0R = JpsxdecTables.XA_K0[filtR];
                                double k1R = JpsxdecTables.XA_K1[filtR];
                                for (int s = 0; s < 28; s++) {
                                    int bL = (byte) sector[dataOff + s * 4 + su];
                                    int bR = (byte) sector[dataOff + s * 4 + su + 1];
                                    double decL = (bL << (8 - shiftL)) + k0L * prev1L + k1L * prev2L;
                                    double decR = (bR << (8 - shiftR)) + k0R * prev1R + k1R * prev2R;
                                    prev2L = prev1L; prev1L = decL;
                                    prev2R = prev1R; prev1R = decR;
                                    short sL = clampPcm(Math.round(decL));
                                    short sR = clampPcm(Math.round(decR));
                                    pcmChunk[pcmOutPos++] = (byte) (sL & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) ((sL >>> 8) & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) (sR & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) ((sR >>> 8) & 0xFF);
                                }
                            } else {
                                for (int s = 0; s < 28; s++) {
                                    int bL = (byte) sector[dataOff + s * 4 + su];
                                    double dec = (bL << (8 - shiftL)) + k0L * prev1L + k1L * prev2L;
                                    prev2L = prev1L; prev1L = dec;
                                    short sL = clampPcm(Math.round(dec));
                                    pcmChunk[pcmOutPos++] = (byte) (sL & 0xFF);
                                    pcmChunk[pcmOutPos++] = (byte) ((sL >>> 8) & 0xFF);
                                }
                            }
                        }
                    }
                    src += 128;
                }

                raf.write(pcmChunk, 0, pcmOutPos);
                pcmDataBytes += pcmOutPos;

                long now = System.currentTimeMillis();
                if (now - lastProgressMs >= PROGRESS_THROTTLE_MS) {
                    lastProgressMs = now;
                    float pct = (totalSectors > 0) ? Math.min(99.5f, (float) (sectorIdx * 100.0 / totalSectors)) : 0f;
                    double elapsedS = Math.max(0.001, (now - startMs) / 1000.0);
                    emitProgress(callback, sectorIdx, totalSectors, -1L, -1L, pcmDataBytes + 44, pct, 0.0, (sectorIdx / 150.0) / elapsedS);
                }
            }

            if (isCancelled()) return STATUS_ERR_CANCELLED;

            byte[] wavHdr = buildWavHeader((int) pcmDataBytes, outSampleRate, outChannels, 16);
            raf.seek(0);
            raf.write(wavHdr);
        } catch (IOException e) {
            emitLog(callback, LOG_ERROR, "Failed XA->WAV conversion: " + e.getMessage());
            return STATUS_ERR_OUTPUT;
        }

        emitProgress(callback, sectorIdx, totalSectors, -1L, -1L, pcmDataBytes + 44, 100f, 0.0, 1.0);
        return STATUS_OK;
    }

    private static byte[] buildWavHeader(int dataBytes, int sampleRate, int channels, int bits) {
        byte[] h = new byte[44];
        int byteRate = sampleRate * channels * (bits >> 3);
        int blockAlign = channels * (bits >> 3);
        h[0] = 'R'; h[1] = 'I'; h[2] = 'F'; h[3] = 'F';
        writeLe32(h, 4, dataBytes + 36);
        h[8] = 'W'; h[9] = 'A'; h[10] = 'V'; h[11] = 'E';
        h[12] = 'f'; h[13] = 'm'; h[14] = 't'; h[15] = ' ';
        writeLe32(h, 16, 16);
        h[20] = 1; h[21] = 0; // PCM
        h[22] = (byte) channels; h[23] = 0;
        writeLe32(h, 24, sampleRate);
        writeLe32(h, 28, byteRate);
        h[32] = (byte) blockAlign; h[33] = 0;
        h[34] = (byte) bits; h[35] = 0;
        h[36] = 'd'; h[37] = 'a'; h[38] = 't'; h[39] = 'a';
        writeLe32(h, 40, dataBytes);
        return h;
    }

    private static void writeLe32(byte[] b, int off, int v) {
        b[off] = (byte) (v & 0xFF);
        b[off + 1] = (byte) ((v >>> 8) & 0xFF);
        b[off + 2] = (byte) ((v >>> 16) & 0xFF);
        b[off + 3] = (byte) ((v >>> 24) & 0xFF);
    }

    private static short clampPcm(long v) {
        if (v < -32768L) return -32768;
        if (v > 32767L) return 32767;
        return (short) v;
    }

    private static int getXaBaseInterleave(boolean stereo, int freq, int bps) {
        int base = 4;
        if (!stereo) base *= 2;
        if (freq == 18900) base *= 2;
        if (bps == 8) base /= 2;
        return Math.max(1, base);
    }

    private static int buildXaCodingInfo(boolean stereo, int freq, int bps) {
        int info = 0;
        if (stereo) info |= 0x01;
        if (freq == 18900) info |= 0x04;
        if (bps == 8) info |= 0x10;
        return info;
    }

    private static void emitProgress(
            PsxAvEncCallback callback,
            long currentFrame,
            long totalFrames,
            long currentPtsUs,
            long totalDurationUs,
            long bytesWritten,
            float percentage,
            double avgQuantScale,
            double encodingSpeed
    ) {
        if (callback != null) {
            callback.onProgress(currentFrame, totalFrames, currentPtsUs, totalDurationUs, bytesWritten, percentage, avgQuantScale, encodingSpeed);
        }
    }

    private static void emitLog(PsxAvEncCallback callback, int level, String message) {
        if (callback != null && message != null) {
            callback.onLog(level, message);
        }
    }
}
