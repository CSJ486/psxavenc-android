package com.example.jpsxdec;

import java.io.Closeable;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

/**
 * High-speed, pure-Java MDEC encoder ported from jPSXdec
 * (MacroBlockEncoder, MdecEncoder, BitStreamCompressor_STRv2/STRv3).
 *
 * Designed for zero-lag Android encoding:
 * - No String concatenation or per-code object allocations
 * - Parallel macroblock FDCT using a bounded reusable worker pool
 * - Primitive bit writer packing MSB-first into 16-bit little-endian words
 */
public final class JpsxdecMdecEncoder implements Closeable {

    public static final int BS_CODEC_V2 = 0;
    public static final int BS_CODEC_V3 = 1;
    public static final int BS_CODEC_V3DC = 2;

    public static final int VIDEO_QUALITY_HIGH = 0;
    public static final int VIDEO_QUALITY_MEDIUM = 1;
    public static final int VIDEO_QUALITY_LOW = 2;
    public static final int VIDEO_QUALITY_AUTO = 3;

    public static final int VIDEO_TUNE_BALANCED = 0;
    public static final int VIDEO_TUNE_CRISP = 1;
    public static final int VIDEO_TUNE_COMPACT = 2;

    public static final int FORMAT_STR = 0;
    public static final int FORMAT_STRCD = 1;
    public static final int FORMAT_STRV = 2;

    private final int bsCodec;
    private final int videoWidth;
    private final int videoHeight;
    private final int mbWidth;
    private final int mbHeight;
    private final int mbCount;
    private final int videoQuality;
    private final int videoTune;

    // 6 blocks per macroblock (Cr, Cb, Y1, Y2, Y3, Y4), 64 DCT coefficients each, column-major MBs
    private final double[] dctBlocks;
    private final int workerCount;
    private final ExecutorService workerPool;
    private final ThreadLocal<double[]> tempScratch = new ThreadLocal<double[]>() {
        @Override
        protected double[] initialValue() {
            return new double[128]; // [0..63] pixel block, [64..127] FDCT temp
        }
    };

    // Frame output & bit writer state
    private byte[] frameOutput;
    private int frameMaxSize;
    private int frameDataOffset;
    private int frameIndex;
    private int bytesUsed;
    private int quantScale;
    private int uncompHwordsUsed;
    private int blocksUsed;
    private long quantScaleSum;

    // Frame budget overflow accumulator (matching psxavenc/mdec.c)
    public int frameBlockBaseOverflow;
    public int frameBlockOverflowDen = 1;
    public int frameBlockOverflowNum = 0;

    // Adaptive auto quantization smoothing
    private int autoPrevTargetQ = 1;

    // Bit-writer state (16-bit LE words, MSB-first bit stream)
    private int bitsValue = 0;
    private int bitsLeft = 16;

    // STR V3 differential DC predictors (multiples of 4)
    private int prevCrDc = 0;
    private int prevCbDc = 0;
    private int prevYDc = 0;

    // STR output header reusable buffer
    private final byte[] mdecHeader8 = new byte[8];
    private final int[] quantTable = new int[64];

    public JpsxdecMdecEncoder(int bsCodec, int videoWidth, int videoHeight, int videoQuality) {
        this(bsCodec, videoWidth, videoHeight, videoQuality, VIDEO_TUNE_BALANCED, 0);
    }

    public JpsxdecMdecEncoder(
            int bsCodec,
            int videoWidth,
            int videoHeight,
            int videoQuality,
            int videoTune,
            int maxThreads
    ) {
        if ((videoWidth & 15) != 0 || (videoHeight & 15) != 0 || videoWidth <= 0 || videoHeight <= 0) {
            throw new IllegalArgumentException("Video dimensions must be positive multiples of 16: " + videoWidth + "x" + videoHeight);
        }
        this.bsCodec = bsCodec;
        this.videoWidth = videoWidth;
        this.videoHeight = videoHeight;
        this.mbWidth = videoWidth >> 4;
        this.mbHeight = videoHeight >> 4;
        this.mbCount = mbWidth * mbHeight;
        this.videoQuality = videoQuality;
        this.videoTune = videoTune;
        this.dctBlocks = new double[mbCount * 6 * 64];

        int cores = Math.max(1, Runtime.getRuntime().availableProcessors());
        int cappedCores = (maxThreads > 0) ? Math.min(maxThreads, cores) : cores;
        this.workerCount = Math.min(4, Math.max(1, cappedCores));
        this.workerPool = (this.workerCount > 1 && this.mbCount >= 64)
                ? Executors.newFixedThreadPool(this.workerCount)
                : null;
    }

    public int getVideoWidth() {
        return videoWidth;
    }

    public int getVideoHeight() {
        return videoHeight;
    }

    public int getFrameIndex() {
        return frameIndex;
    }

    public int getBytesUsed() {
        return bytesUsed;
    }

    public int getLastQuantScale() {
        return quantScale;
    }

    public double getAverageQuantScale() {
        return frameIndex > 0 ? (double) quantScaleSum / (double) frameIndex : 0.0;
    }

    public void setFrameMaxSize(int maxBytes) {
        this.frameMaxSize = maxBytes;
        ensureFrameCapacity(maxBytes);
    }

    public void resetFrameStateForStream() {
        this.frameDataOffset = 0;
        this.frameMaxSize = 0;
        this.frameIndex = 0;
        this.bytesUsed = 0;
        this.quantScale = 1;
        this.quantScaleSum = 0;
        this.autoPrevTargetQ = 1;
    }

    private void ensureFrameCapacity(int requiredBytes) {
        if (frameOutput == null || frameOutput.length < requiredBytes) {
            frameOutput = new byte[Math.max(requiredBytes, 4096)];
        }
    }

    public byte[] getFrameOutputBuffer() {
        return frameOutput;
    }

    /**
     * Exposes separable 2D 8x8 FDCT matching jpsxdec's PsxMdecIDCT_double.DCT
     * for unit verification and block-level processing.
     */
    public static void fdct8x8(double[] input, int inputOffset, double[] output, int outputOffset, double[] temp64) {
        final double[] cos = JpsxdecTables.PSX_COSINE_MATRIX;
        for (int x = 0; x < 8; x++) {
            final double p0 = input[inputOffset + x];
            final double p1 = input[inputOffset + x + 8];
            final double p2 = input[inputOffset + x + 16];
            final double p3 = input[inputOffset + x + 24];
            final double p4 = input[inputOffset + x + 32];
            final double p5 = input[inputOffset + x + 40];
            final double p6 = input[inputOffset + x + 48];
            final double p7 = input[inputOffset + x + 56];

            for (int y = 0; y < 8; y++) {
                final int cy = y * 8;
                temp64[x + cy] =
                        p0 * cos[cy] +
                        p1 * cos[cy + 1] +
                        p2 * cos[cy + 2] +
                        p3 * cos[cy + 3] +
                        p4 * cos[cy + 4] +
                        p5 * cos[cy + 5] +
                        p6 * cos[cy + 6] +
                        p7 * cos[cy + 7];
            }
        }

        for (int y = 0; y < 8; y++) {
            final int ry = y * 8;
            final double t0 = temp64[ry];
            final double t1 = temp64[ry + 1];
            final double t2 = temp64[ry + 2];
            final double t3 = temp64[ry + 3];
            final double t4 = temp64[ry + 4];
            final double t5 = temp64[ry + 5];
            final double t6 = temp64[ry + 6];
            final double t7 = temp64[ry + 7];

            for (int x = 0; x < 8; x++) {
                final int cx = x * 8;
                output[outputOffset + x + ry] =
                        t0 * cos[cx] +
                        t1 * cos[cx + 1] +
                        t2 * cos[cx + 2] +
                        t3 * cos[cx + 3] +
                        t4 * cos[cx + 4] +
                        t5 * cos[cx + 5] +
                        t6 * cos[cx + 6] +
                        t7 * cos[cx + 7];
            }
        }
    }

    private void computeBlockDct(
            byte[] plane,
            int stride,
            int px,
            int py,
            double[] scratch128,
            int dctDestOffset
    ) {
        for (int row = 0; row < 8; row++) {
            int srcOff = (py + row) * stride + px;
            int dstOff = row << 3;
            for (int col = 0; col < 8; col++) {
                scratch128[dstOff + col] = (plane[srcOff + col] & 0xFF) - 128;
            }
        }
        fdct8x8WithOffsetTemp(scratch128, dctBlocks, dctDestOffset);
    }

    private static void fdct8x8WithOffsetTemp(double[] scratch128, double[] output, int outputOffset) {
        final double[] cos = JpsxdecTables.PSX_COSINE_MATRIX;
        for (int x = 0; x < 8; x++) {
            final double p0 = scratch128[x];
            final double p1 = scratch128[x + 8];
            final double p2 = scratch128[x + 16];
            final double p3 = scratch128[x + 24];
            final double p4 = scratch128[x + 32];
            final double p5 = scratch128[x + 40];
            final double p6 = scratch128[x + 48];
            final double p7 = scratch128[x + 56];

            for (int y = 0; y < 8; y++) {
                final int cy = y * 8;
                scratch128[64 + x + cy] =
                        p0 * cos[cy] +
                        p1 * cos[cy + 1] +
                        p2 * cos[cy + 2] +
                        p3 * cos[cy + 3] +
                        p4 * cos[cy + 4] +
                        p5 * cos[cy + 5] +
                        p6 * cos[cy + 6] +
                        p7 * cos[cy + 7];
            }
        }

        for (int y = 0; y < 8; y++) {
            final int ry = y * 8;
            final double t0 = scratch128[64 + ry];
            final double t1 = scratch128[64 + ry + 1];
            final double t2 = scratch128[64 + ry + 2];
            final double t3 = scratch128[64 + ry + 3];
            final double t4 = scratch128[64 + ry + 4];
            final double t5 = scratch128[64 + ry + 5];
            final double t6 = scratch128[64 + ry + 6];
            final double t7 = scratch128[64 + ry + 7];

            for (int x = 0; x < 8; x++) {
                final int cx = x * 8;
                output[outputOffset + x + ry] =
                        t0 * cos[cx] +
                        t1 * cos[cx + 1] +
                        t2 * cos[cx + 2] +
                        t3 * cos[cx + 3] +
                        t4 * cos[cx + 4] +
                        t5 * cos[cx + 5] +
                        t6 * cos[cx + 6] +
                        t7 * cos[cx + 7];
            }
        }
    }

    private void computeDctSlice(int startMb, int endMb, byte[] yPlane, byte[] cbPlane, byte[] crPlane) {
        final double[] scratch = tempScratch.get();
        final int lumaStride = videoWidth;
        final int chromaStride = videoWidth >> 1;

        for (int mbIdx = startMb; mbIdx < endMb; mbIdx++) {
            final int mbX = mbIdx / mbHeight;
            final int mbY = mbIdx % mbHeight;
            final int dctBase = mbIdx * 384; // 6 blocks * 64
            final int cx = mbX << 3;
            final int cy = mbY << 3;
            final int lx = mbX << 4;
            final int ly = mbY << 4;

            computeBlockDct(crPlane, chromaStride, cx, cy, scratch, dctBase);
            computeBlockDct(cbPlane, chromaStride, cx, cy, scratch, dctBase + 64);
            computeBlockDct(yPlane, lumaStride, lx, ly, scratch, dctBase + 128);
            computeBlockDct(yPlane, lumaStride, lx + 8, ly, scratch, dctBase + 192);
            computeBlockDct(yPlane, lumaStride, lx, ly + 8, scratch, dctBase + 256);
            computeBlockDct(yPlane, lumaStride, lx + 8, ly + 8, scratch, dctBase + 320);
        }
    }

    private void runParallelDct(final byte[] yPlane, final byte[] cbPlane, final byte[] crPlane) {
        if (workerPool == null) {
            computeDctSlice(0, mbCount, yPlane, cbPlane, crPlane);
            return;
        }

        final int sliceSize = (mbCount + workerCount - 1) / workerCount;
        List<Callable<Void>> tasks = new ArrayList<>(workerCount);
        for (int t = 0; t < workerCount; t++) {
            final int startMb = t * sliceSize;
            final int endMb = Math.min(mbCount, startMb + sliceSize);
            if (startMb >= endMb) break;
            tasks.add(() -> {
                computeDctSlice(startMb, endMb, yPlane, cbPlane, crPlane);
                return null;
            });
        }

        try {
            List<Future<Void>> futures = workerPool.invokeAll(tasks);
            for (Future<Void> f : futures) {
                f.get();
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            computeDctSlice(0, mbCount, yPlane, cbPlane, crPlane);
        } catch (ExecutionException e) {
            throw new IllegalStateException("FDCT worker failed", e.getCause());
        }
    }

    private int computeStartQuantScale() {
        // Keep all user-selectable quality levels crisp and block-free (q1..q3)
        if (videoQuality == VIDEO_QUALITY_LOW) return 3;
        if (videoQuality == VIDEO_QUALITY_MEDIUM) return 2;
        if (videoQuality != VIDEO_QUALITY_AUTO) return 1;

        // Auto mode: evaluate weighted AC energy on Luma blocks and smooth transitions across q1..q4
        if (mbCount <= 0) return 1;
        double totalEnergy = 0.0;
        for (int mbIdx = 0; mbIdx < mbCount; mbIdx++) {
            int dctBase = mbIdx * 384;
            for (int b = 2; b < 6; b++) {
                int blkOff = dctBase + b * 64;
                for (int k = 1; k < 16; k++) {
                    double v = dctBlocks[blkOff + k];
                    totalEnergy += (v >= 0.0) ? v : -v;
                }
            }
        }

        double avgAc = totalEnergy / (mbCount * 4.0 * 15.0);
        // Scale relative to jPSXdec's PsxMdecIDCT_double (~8x smaller than AVDCT)
        int targetQ;
        if (avgAc > 19.375) {
            targetQ = 4;
        } else if (avgAc > 13.125) {
            targetQ = 3;
        } else if (avgAc > 8.125) {
            targetQ = 2;
        } else {
            targetQ = 1;
        }

        int prevQ = (autoPrevTargetQ >= 1 && autoPrevTargetQ <= 4) ? autoPrevTargetQ : targetQ;
        if (targetQ > prevQ + 1) {
            targetQ = prevQ + 1;
        } else if (targetQ < prevQ - 1) {
            targetQ = prevQ - 1;
        }
        return targetQ;
    }

    private boolean flushBits(int limitBytes) {
        if (bitsLeft < 16) {
            if (bytesUsed + 2 > limitBytes) {
                return false;
            }
            frameOutput[bytesUsed++] = (byte) (bitsValue & 0xFF);
            frameOutput[bytesUsed++] = (byte) ((bitsValue >>> 8) & 0xFF);
        }
        bitsLeft = 16;
        bitsValue = 0;
        return true;
    }

    private boolean encodeBits(int bitLen, int val, int limitBytes) {
        if (bitLen > 16) {
            int hiBits = bitLen - 16;
            if (!encodeBits(hiBits, val >>> 16, limitBytes)) {
                return false;
            }
            bitLen = 16;
            val &= 0xFFFF;
        }

        if (bitsLeft == 0) {
            if (!flushBits(limitBytes)) {
                return false;
            }
        }

        while (bitLen > bitsLeft) {
            int outVal = val >>> (bitLen - bitsLeft);
            bitsValue |= outVal;
            bitLen -= bitsLeft;
            val &= (1 << bitLen) - 1;
            if (!flushBits(limitBytes)) {
                return false;
            }
        }

        if (bitLen >= 1) {
            int outVal = val << (bitsLeft - bitLen);
            bitsValue |= outVal;
            bitsLeft -= bitLen;
        }
        return true;
    }

    private boolean encodeDctBlock(
            int dctOffset,
            int blockType,
            int qscale,
            int maxAcIdx,
            int payloadLimit,
            boolean allowAc
    ) {
        final double dcVal = dctBlocks[dctOffset] / JpsxdecTables.PSX_DEFAULT_QUANT_MATRIX[0];
        int dc = (int) Math.round(dcVal);

        if (bsCodec == BS_CODEC_V2) {
            dc = JpsxdecTables.COEFF_CLAMP_MAP[dc & 0xFFFF];
            if (!encodeBits(10, dc & 0x3FF, payloadLimit)) {
                return false;
            }
        } else {
            // STR v3 / v3dc: DC rounded to nearest multiple of 4, stored differentially per Cr / Cb / Y.
            // Clamp rounded/4 to [-128..127] so DC stays in [-512..508] and delta/4 stays in [-255..255].
            int dcDiv4 = (int) Math.round(dcVal / 4.0);
            if (dcDiv4 < -128) dcDiv4 = -128;
            else if (dcDiv4 > 127) dcDiv4 = 127;
            int dcRound4 = dcDiv4 * 4;

            int delta;
            int[] dcTable;
            if (blockType == 0) {
                delta = (dcRound4 - prevCrDc) >> 2;
                prevCrDc = dcRound4;
                dcTable = JpsxdecTables.DC_CHROMA_HUFFMAN;
            } else if (blockType == 1) {
                delta = (dcRound4 - prevCbDc) >> 2;
                prevCbDc = dcRound4;
                dcTable = JpsxdecTables.DC_CHROMA_HUFFMAN;
            } else {
                delta = (dcRound4 - prevYDc) >> 2;
                prevYDc = dcRound4;
                dcTable = JpsxdecTables.DC_LUMA_HUFFMAN;
            }

            if (bsCodec == BS_CODEC_V3DC) {
                if (delta < -128) delta += 256;
                else if (delta > 128) delta -= 256;
            }

            int huff = dcTable[delta & 0x1FF];
            if (!encodeBits(huff >>> 24, huff & 0xFFFFFF, payloadLimit)) {
                return false;
            }
        }

        if (allowAc && maxAcIdx > 1) {
            final int[] zigZag = JpsxdecTables.REVERSE_ZIG_ZAG;
            final int[] qMat = JpsxdecTables.PSX_DEFAULT_QUANT_MATRIX;
            final short[] clamp = JpsxdecTables.COEFF_CLAMP_MAP;
            final int[] acTable = JpsxdecTables.AC_HUFFMAN_TABLE;

            int effAcLimit = Math.min(64, maxAcIdx);
            if (videoTune == VIDEO_TUNE_COMPACT && effAcLimit > 52) {
                effAcLimit = 52;
            }

            int zeroes = 0;
            for (int i = 1; i < effAcLimit; i++) {
                int ri = zigZag[i];
                double qf = dctBlocks[dctOffset + ri] * 8.0 / (double) (qMat[ri] * qscale);
                double absQf = (qf >= 0.0) ? qf : -qf;

                if (videoTune != VIDEO_TUNE_CRISP && qscale <= 4) {
                    if (videoTune == VIDEO_TUNE_BALANCED) {
                        if (absQf < 0.625 && i >= 24) {
                            zeroes++;
                            continue;
                        }
                        if (i >= 36 && absQf < 1.15) {
                            zeroes++;
                            continue;
                        }
                    } else if (videoTune == VIDEO_TUNE_COMPACT) {
                        if (absQf < 0.72 && i >= 16) {
                            zeroes++;
                            continue;
                        }
                        if (i >= 24 && absQf < 1.35) {
                            zeroes++;
                            continue;
                        }
                    }
                }

                int ac = clamp[((int) Math.round(qf)) & 0xFFFF];
                if (ac == 0) {
                    zeroes++;
                } else {
                    int huff = acTable[(zeroes << 10) | (ac & 0x3FF)];
                    if (!encodeBits(huff >>> 24, huff & 0xFFFFFF, payloadLimit)) {
                        return false;
                    }
                    zeroes = 0;
                    uncompHwordsUsed++;
                }
            }
        }

        if (!encodeBits(JpsxdecTables.END_OF_BLOCK_LEN, JpsxdecTables.END_OF_BLOCK_BITS, payloadLimit)) {
            return false;
        }
        uncompHwordsUsed += 2;
        return true;
    }

    private boolean runQuantPass(int qscale, int maxAcIdx, boolean dcOnlyFallback) {
        Arrays.fill(frameOutput, 0, Math.min(8, frameMaxSize), (byte) 0);

        prevCrDc = 0;
        prevCbDc = 0;
        prevYDc = 0;

        bitsValue = 0;
        bitsLeft = 16;
        uncompHwordsUsed = 0;
        bytesUsed = 8;

        final int payloadLimit = frameMaxSize - 4;
        if (payloadLimit < 12) {
            return false;
        }

        final int endOfFrameBits = (bsCodec == BS_CODEC_V2)
                ? JpsxdecTables.STR_V2_EOF_BITS
                : JpsxdecTables.STR_V3_EOF_BITS;

        for (int mbIdx = 0; mbIdx < mbCount; mbIdx++) {
            int dctBase = mbIdx * 384;
            for (int b = 0; b < 6; b++) {
                boolean allowAc = !dcOnlyFallback || (bytesUsed < (payloadLimit - 32));
                if (!encodeDctBlock(dctBase + b * 64, b, qscale, maxAcIdx, payloadLimit, allowAc)) {
                    return false;
                }
            }
        }

        if (!encodeBits(JpsxdecTables.STR_EOF_LEN, endOfFrameBits, frameMaxSize)) {
            return false;
        }
        return flushBits(frameMaxSize);
    }

    /**
     * Encodes one planar YUV420p frame into {@link #getFrameOutputBuffer()} within {@link #frameMaxSize}.
     *
     * @return true if encoded cleanly, false if frame exceeds sector budget even at max quantization.
     */
    public boolean encodeFrameBs(byte[] yPlane, byte[] cbPlane, byte[] crPlane) {
        ensureFrameCapacity(frameMaxSize);
        runParallelDct(yPlane, cbPlane, crPlane);

        int startQ = computeStartQuantScale();
        if (videoQuality == VIDEO_QUALITY_AUTO) {
            autoPrevTargetQ = startQ;
        }

        boolean fitted = false;
        for (int q = startQ; q <= 4; q++) {
            if (runQuantPass(q, 64, false)) {
                quantScale = q;
                fitted = true;
                break;
            }
        }

        // Progressive high-frequency AC trim before raising qscale high enough to cause blocking
        if (!fitted) {
            final int[] trimQs = { 5, 6, 7, 9 };
            final int[] trimAcs = { 44, 34, 26, 20 };
            for (int i = 0; i < trimQs.length; i++) {
                int tq = Math.max(startQ, trimQs[i]);
                if (runQuantPass(tq, trimAcs[i], false)) {
                    quantScale = tq;
                    fitted = true;
                    break;
                }
            }
        }

        // Fast binary search on qscale in [10..48] for constrained CD budgets
        if (!fitted) {
            int lo = Math.max(10, startQ);
            int hi = 48;
            int bestQ = -1;
            int lastPassQ = -1;
            int bestBytes = 0;
            int bestHwords = 0;
            if (lo <= hi) {
                while (lo <= hi) {
                    int mid = (lo + hi) >>> 1;
                    lastPassQ = mid;
                    if (runQuantPass(mid, 28, false)) {
                        bestQ = mid;
                        bestBytes = bytesUsed;
                        bestHwords = uncompHwordsUsed;
                        hi = mid - 1;
                    } else {
                        lo = mid + 1;
                    }
                }
                if (bestQ > 0) {
                    if (bestQ != lastPassQ) {
                        runQuantPass(bestQ, 28, false);
                    } else {
                        bytesUsed = bestBytes;
                        uncompHwordsUsed = bestHwords;
                    }
                    quantScale = bestQ;
                    fitted = true;
                }
            }
        }

        if (!fitted) {
            for (int q = 49; q < 64; q++) {
                if (runQuantPass(q, 20, false)) {
                    quantScale = q;
                    fitted = true;
                    break;
                }
            }
        }

        if (!fitted) {
            quantScale = 63;
            if (!runQuantPass(63, 1, true)) {
                return false;
            }
        }

        uncompHwordsUsed += 2;
        quantScaleSum += quantScale;

        // MDEC DMA transfers in 32-word (64 halfword) chunks
        uncompHwordsUsed = (uncompHwordsUsed + 0x3F) & ~0x3F;
        blocksUsed = (uncompHwordsUsed + 1) >>> 1;

        // Round frame size up to multiple of 4 within budget and zero-pad tail once
        bytesUsed = (bytesUsed + 3) & ~3;
        if (bytesUsed > frameMaxSize) {
            bytesUsed = frameMaxSize;
        }
        if (bytesUsed < frameMaxSize) {
            Arrays.fill(frameOutput, bytesUsed, frameMaxSize, (byte) 0);
        }

        int version = (bsCodec == BS_CODEC_V2) ? 2 : 3;
        frameOutput[0] = (byte) (blocksUsed & 0xFF);
        frameOutput[1] = (byte) ((blocksUsed >>> 8) & 0xFF);
        frameOutput[2] = 0x00;
        frameOutput[3] = 0x38;
        frameOutput[4] = (byte) (quantScale & 0xFF);
        frameOutput[5] = (byte) ((quantScale >>> 8) & 0xFF);
        frameOutput[6] = (byte) version;
        frameOutput[7] = 0x00;

        System.arraycopy(frameOutput, 0, mdecHeader8, 0, 8);
        return true;
    }

    /**
     * Checks if the encoder needs a new frame before writing the next STR sector,
     * encodes that frame via the supplied frame provider, and writes a 2048-byte STR chunk
     * into {@code sectorOutput} at the format-appropriate payload offset.
     *
     * @return number of frames consumed (0 or 1), or -1 on encoding failure / EOF.
     */
    public interface FrameProvider {
        boolean readNextFrameYuv420(byte[] yPlane, byte[] cbPlane, byte[] crPlane);
    }

    public int encodeSectorStr(
            int strFormat,
            int strVideoId,
            FrameProvider frameProvider,
            byte[] yPlane,
            byte[] cbPlane,
            byte[] crPlane,
            byte[] sectorOutput
    ) {
        int framesUsed = 0;
        while (frameDataOffset >= frameMaxSize) {
            if (!frameProvider.readNextFrameYuv420(yPlane, cbPlane, crPlane)) {
                return -1;
            }
            frameIndex++;
            frameBlockOverflowNum += frameBlockBaseOverflow;
            int chunks = frameBlockOverflowNum / frameBlockOverflowDen;
            frameBlockOverflowNum %= frameBlockOverflowDen;
            if (chunks < 1) chunks = 1;
            setFrameMaxSize(chunks * 2016);
            frameDataOffset = 0;

            if (!encodeFrameBs(yPlane, cbPlane, crPlane)) {
                return -1;
            }
            framesUsed++;
        }

        int offset;
        if (strFormat == FORMAT_STR) {
            offset = 0x008;
        } else if (strFormat == FORMAT_STRCD) {
            offset = 0x018;
        } else {
            offset = 0x000;
        }

        int chunkIndex = frameDataOffset / 2016;
        int chunkCount = frameMaxSize / 2016;

        JpsxdecCdSectorBuilder.writeStrVideoSectorHeader(
                sectorOutput,
                offset,
                strVideoId,
                chunkIndex,
                chunkCount,
                frameIndex,
                bytesUsed,
                videoWidth,
                videoHeight,
                mdecHeader8
        );

        System.arraycopy(frameOutput, frameDataOffset, sectorOutput, offset + 0x20, 2016);
        frameDataOffset += 2016;
        return framesUsed;
    }

    @Override
    public void close() {
        if (workerPool != null) {
            workerPool.shutdownNow();
        }
    }
}
