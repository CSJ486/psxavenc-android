package com.example.jpsxdec;

import android.media.AudioFormat;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaExtractor;
import android.media.MediaFormat;

import java.io.BufferedInputStream;
import java.io.Closeable;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;

/**
 * Pure-Java + Android MediaCodec streaming media decoder for the jPSXdec engine.
 * - Direct pure-Java RIFF/WAV streaming PCM reader (no MediaExtractor overhead for WAV)
 * - Hardware-accelerated MediaExtractor + MediaCodec video & audio streaming decoder
 * - Precomputed LUT fast YUV420 scaler with rotation & aspect-ratio letterboxing
 * - Linear-interpolating streaming audio resampler into a compact FIFO buffer
 */
public final class JpsxdecMediaDecoder implements Closeable {

    private final String inputPath;
    private final boolean needVideo;
    private final boolean needAudio;

    // Target video configuration
    private int targetWidth;
    private int targetHeight;
    private final int fpsNum;
    private final int fpsDen;
    private final boolean ignoreAspectRatio;

    // Target audio configuration
    private final int targetAudioChannels;
    private final int targetAudioRate;

    // Metadata
    private long durationUs = -1L;
    private int srcVideoWidth = 0;
    private int srcVideoHeight = 0;
    private int srcVideoRotation = 0;
    private boolean hasVideoStream = false;
    private boolean hasAudioStream = false;

    // Audio decoders (either WAV or MediaExtractor+MediaCodec)
    private WavPcmReader wavReader;
    private MediaExtractor audioExtractor;
    private MediaCodec audioCodec;
    private int audioSrcRate = 44100;
    private int audioSrcChannels = 2;
    private int audioPcmEncoding = AudioFormat.ENCODING_PCM_16BIT;
    private boolean audioExtractorEos = false;
    private boolean audioCodecEos = false;

    // Streaming audio resampler state
    private double audioResamplePos = 0.0;
    private short[] audioPrevFrame;
    private boolean hasAudioPrevFrame = false;
    private short[] audioFifo = new short[32768];
    private int audioFifoCount = 0; // total interleaved shorts buffered
    private short[] rawAudioScratch = new short[16384];

    // Video decoder state
    private MediaExtractor videoExtractor;
    private MediaCodec videoCodec;
    private int videoColorFormat = 0;
    private int videoStride = 0;
    private int videoSliceHeight = 0;
    private boolean videoExtractorEos = false;
    private boolean videoCodecEos = false;
    private boolean hasDecodedFrame = false;
    private long lastDecodedPtsUs = Long.MIN_VALUE;
    private long outFrameIndex = 0;

    // Precomputed video scaling LUTs & canvas bounds
    private boolean lutInitialized = false;
    private int lutSrcW = -1;
    private int lutSrcH = -1;
    private int lutRot = 0;
    private int drawX0, drawY0, drawW, drawH;
    private int[] lumaSrcX;
    private int[] lumaSrcY;
    private int[] chromaSrcX;
    private int[] chromaSrcY;

    // Held resized YUV420p frame for FPS upsampling
    private byte[] heldY;
    private byte[] heldCb;
    private byte[] heldCr;

    public JpsxdecMediaDecoder(
            String inputPath,
            boolean needVideo,
            boolean needAudio,
            int requestedVideoWidth,
            int requestedVideoHeight,
            int fpsNum,
            int fpsDen,
            boolean ignoreAspectRatio,
            int targetAudioChannels,
            int targetAudioRate
    ) throws IOException {
        this.inputPath = inputPath;
        this.needVideo = needVideo;
        this.needAudio = needAudio;
        this.targetWidth = (requestedVideoWidth > 0) ? ((requestedVideoWidth + 15) & ~15) : 320;
        this.targetHeight = (requestedVideoHeight > 0) ? ((requestedVideoHeight + 15) & ~15) : 240;
        this.fpsNum = Math.max(1, fpsNum);
        this.fpsDen = Math.max(1, fpsDen);
        this.ignoreAspectRatio = ignoreAspectRatio;
        this.targetAudioChannels = Math.max(1, targetAudioChannels);
        this.targetAudioRate = Math.max(8000, targetAudioRate);
        this.audioPrevFrame = new short[this.targetAudioChannels];

        openStreams();
    }

    private void openStreams() throws IOException {
        File file = new File(inputPath);
        if (!file.exists() || !file.isFile() || file.length() < 12) {
            throw new IOException("Input file not found or invalid: " + inputPath);
        }

        // Fast pure-Java RIFF/WAV path if file begins with RIFF..WAVE
        if (!needVideo && needAudio && isWavFile(file)) {
            this.wavReader = new WavPcmReader(file);
            this.hasAudioStream = true;
            this.audioSrcRate = wavReader.sampleRate;
            this.audioSrcChannels = wavReader.channels;
            this.durationUs = wavReader.getDurationUs();
            return;
        }

        if (needVideo) {
            initVideoTrack();
        }
        if (needAudio) {
            if (isWavFile(file)) {
                this.wavReader = new WavPcmReader(file);
                this.hasAudioStream = true;
                this.audioSrcRate = wavReader.sampleRate;
                this.audioSrcChannels = wavReader.channels;
                if (this.durationUs < 0) {
                    this.durationUs = wavReader.getDurationUs();
                }
            } else {
                initAudioTrack();
            }
        }
    }

    private static boolean isWavFile(File file) {
        try (FileInputStream fis = new FileInputStream(file)) {
            byte[] hdr = new byte[12];
            int n = fis.read(hdr);
            if (n < 12) return false;
            return hdr[0] == 'R' && hdr[1] == 'I' && hdr[2] == 'F' && hdr[3] == 'F'
                    && hdr[8] == 'W' && hdr[9] == 'A' && hdr[10] == 'V' && hdr[11] == 'E';
        } catch (IOException ignored) {
            return false;
        }
    }

    private void initVideoTrack() throws IOException {
        MediaExtractor ex = new MediaExtractor();
        try {
            ex.setDataSource(inputPath);
            int trackIndex = -1;
            MediaFormat format = null;
            for (int i = 0; i < ex.getTrackCount(); i++) {
                MediaFormat f = ex.getTrackFormat(i);
                String mime = f.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("video/")) {
                    trackIndex = i;
                    format = f;
                    break;
                }
            }
            if (trackIndex < 0 || format == null) {
                ex.release();
                return;
            }

            ex.selectTrack(trackIndex);
            this.hasVideoStream = true;
            this.srcVideoWidth = format.getInteger(MediaFormat.KEY_WIDTH);
            this.srcVideoHeight = format.getInteger(MediaFormat.KEY_HEIGHT);
            if (format.containsKey(MediaFormat.KEY_ROTATION)) {
                this.srcVideoRotation = format.getInteger(MediaFormat.KEY_ROTATION);
            }
            if (format.containsKey(MediaFormat.KEY_DURATION)) {
                long d = format.getLong(MediaFormat.KEY_DURATION);
                if (d > this.durationUs) this.durationUs = d;
            }

            if (targetWidth <= 0 || targetHeight <= 0) {
                int effW = (srcVideoRotation == 90 || srcVideoRotation == 270) ? srcVideoHeight : srcVideoWidth;
                int effH = (srcVideoRotation == 90 || srcVideoRotation == 270) ? srcVideoWidth : srcVideoHeight;
                targetWidth = Math.max(16, (effW + 15) & ~15);
                targetHeight = Math.max(16, (effH + 15) & ~15);
            }

            this.heldY = new byte[targetWidth * targetHeight];
            this.heldCb = new byte[(targetWidth >> 1) * (targetHeight >> 1)];
            this.heldCr = new byte[(targetWidth >> 1) * (targetHeight >> 1)];
            fillBlackYuv(heldY, heldCb, heldCr);

            format.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible);
            String mime = format.getString(MediaFormat.KEY_MIME);
            MediaCodec codec = MediaCodec.createDecoderByType(mime);
            codec.configure(format, null, null, 0);
            codec.start();

            this.videoExtractor = ex;
            this.videoCodec = codec;
        } catch (Throwable t) {
            ex.release();
            throw (t instanceof IOException) ? (IOException) t : new IOException("Failed opening video decoder: " + t.getMessage(), t);
        }
    }

    private void initAudioTrack() throws IOException {
        MediaExtractor ex = new MediaExtractor();
        try {
            ex.setDataSource(inputPath);
            int trackIndex = -1;
            MediaFormat format = null;
            for (int i = 0; i < ex.getTrackCount(); i++) {
                MediaFormat f = ex.getTrackFormat(i);
                String mime = f.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith("audio/")) {
                    trackIndex = i;
                    format = f;
                    break;
                }
            }
            if (trackIndex < 0 || format == null) {
                ex.release();
                return;
            }

            ex.selectTrack(trackIndex);
            this.hasAudioStream = true;
            this.audioSrcRate = format.getInteger(MediaFormat.KEY_SAMPLE_RATE);
            this.audioSrcChannels = format.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
            if (format.containsKey(MediaFormat.KEY_PCM_ENCODING)) {
                this.audioPcmEncoding = format.getInteger(MediaFormat.KEY_PCM_ENCODING);
            }
            if (format.containsKey(MediaFormat.KEY_DURATION)) {
                long d = format.getLong(MediaFormat.KEY_DURATION);
                if (d > this.durationUs) this.durationUs = d;
            }

            String mime = format.getString(MediaFormat.KEY_MIME);
            MediaCodec codec = MediaCodec.createDecoderByType(mime);
            codec.configure(format, null, null, 0);
            codec.start();

            this.audioExtractor = ex;
            this.audioCodec = codec;
        } catch (Throwable t) {
            ex.release();
            if (needVideo && !needAudio) return;
            throw (t instanceof IOException) ? (IOException) t : new IOException("Failed opening audio decoder: " + t.getMessage(), t);
        }
    }

    public boolean hasVideoStream() {
        return hasVideoStream;
    }

    public boolean hasAudioStream() {
        return hasAudioStream;
    }

    public int getVideoWidth() {
        return targetWidth;
    }

    public int getVideoHeight() {
        return targetHeight;
    }

    public long getDurationUs() {
        return durationUs;
    }

    public boolean isAudioEndOfInput() {
        if (!hasAudioStream) return true;
        boolean sourceDone = (wavReader != null) ? wavReader.isEof() : audioCodecEos;
        return sourceDone && audioFifoCount == 0;
    }

    public int getBufferedAudioSampleFrames() {
        return audioFifoCount / targetAudioChannels;
    }

    /**
     * Fills the internal audio FIFO until at least {@code minSampleFrames} frames are buffered
     * or end-of-stream is reached. Returns number of frames currently buffered (up to requested).
     */
    public int ensureAudioFrames(int minSampleFrames) throws IOException {
        if (!hasAudioStream) return 0;
        while (getBufferedAudioSampleFrames() < minSampleFrames) {
            if (wavReader != null) {
                if (wavReader.isEof()) break;
                int framesRead = wavReader.readFrames(rawAudioScratch, audioSrcChannels);
                if (framesRead <= 0) break;
                resampleAndPushAudio(rawAudioScratch, framesRead);
            } else {
                if (audioCodecEos) break;
                if (!pumpAudioCodec()) {
                    // Nothing dequeued yet and codec not EOS: loop continues briefly until EOS or output
                }
            }
        }
        return getBufferedAudioSampleFrames();
    }

    /**
     * Copies up to {@code maxFrames} interleaved audio frames into {@code dst},
     * padding remaining frames with silence if caller requests a fixed block size.
     *
     * @return actual source sample frames copied (without counting silence padding).
     */
    public int consumeAudioFrames(short[] dst, int maxFrames, boolean padSilence) {
        int available = getBufferedAudioSampleFrames();
        int copyFrames = Math.min(maxFrames, available);
        int copyShorts = copyFrames * targetAudioChannels;
        if (copyShorts > 0) {
            System.arraycopy(audioFifo, 0, dst, 0, copyShorts);
            int remainingShorts = audioFifoCount - copyShorts;
            if (remainingShorts > 0) {
                System.arraycopy(audioFifo, copyShorts, audioFifo, 0, remainingShorts);
            }
            audioFifoCount = remainingShorts;
        }
        if (padSilence && copyFrames < maxFrames) {
            Arrays.fill(dst, copyShorts, maxFrames * targetAudioChannels, (short) 0);
        }
        return copyFrames;
    }

    private boolean pumpAudioCodec() {
        MediaCodec codec = this.audioCodec;
        MediaExtractor ex = this.audioExtractor;
        if (codec == null || ex == null) {
            audioCodecEos = true;
            return false;
        }

        if (!audioExtractorEos) {
            int inIdx = codec.dequeueInputBuffer(4000);
            if (inIdx >= 0) {
                ByteBuffer buf = codec.getInputBuffer(inIdx);
                if (buf != null) {
                    int size = ex.readSampleData(buf, 0);
                    if (size < 0) {
                        codec.queueInputBuffer(inIdx, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                        audioExtractorEos = true;
                    } else {
                        long pts = ex.getSampleTime();
                        codec.queueInputBuffer(inIdx, 0, size, Math.max(0L, pts), 0);
                        ex.advance();
                    }
                }
            }
        }

        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        int outIdx = codec.dequeueOutputBuffer(info, 4000);
        if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
            MediaFormat outFmt = codec.getOutputFormat();
            if (outFmt.containsKey(MediaFormat.KEY_SAMPLE_RATE)) {
                audioSrcRate = outFmt.getInteger(MediaFormat.KEY_SAMPLE_RATE);
            }
            if (outFmt.containsKey(MediaFormat.KEY_CHANNEL_COUNT)) {
                audioSrcChannels = outFmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT);
            }
            if (outFmt.containsKey(MediaFormat.KEY_PCM_ENCODING)) {
                audioPcmEncoding = outFmt.getInteger(MediaFormat.KEY_PCM_ENCODING);
            }
            return true;
        } else if (outIdx >= 0) {
            boolean eos = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
            ByteBuffer outBuf = codec.getOutputBuffer(outIdx);
            if (outBuf != null && info.size > 0) {
                outBuf.position(info.offset);
                outBuf.limit(info.offset + info.size);
                outBuf.order(ByteOrder.LITTLE_ENDIAN);

                int srcFrames = decodePcmByteBufferToScratch(outBuf, info.size);
                if (srcFrames > 0) {
                    resampleAndPushAudio(rawAudioScratch, srcFrames);
                }
            }
            codec.releaseOutputBuffer(outIdx, false);
            if (eos) {
                audioCodecEos = true;
            }
            return true;
        }
        return false;
    }

    private int decodePcmByteBufferToScratch(ByteBuffer buf, int byteCount) {
        int ch = Math.max(1, audioSrcChannels);
        if (audioPcmEncoding == AudioFormat.ENCODING_PCM_FLOAT) {
            int totalSamples = byteCount / 4;
            ensureRawAudioScratch(totalSamples);
            for (int i = 0; i < totalSamples; i++) {
                float f = buf.getFloat();
                int v = Math.round(f * 32767.0f);
                if (v < -32768) v = -32768;
                else if (v > 32767) v = 32767;
                rawAudioScratch[i] = (short) v;
            }
            return totalSamples / ch;
        } else if (audioPcmEncoding == AudioFormat.ENCODING_PCM_8BIT) {
            ensureRawAudioScratch(byteCount);
            for (int i = 0; i < byteCount; i++) {
                rawAudioScratch[i] = (short) (((buf.get() & 0xFF) - 128) << 8);
            }
            return byteCount / ch;
        } else {
            int totalSamples = byteCount / 2;
            ensureRawAudioScratch(totalSamples);
            for (int i = 0; i < totalSamples; i++) {
                rawAudioScratch[i] = buf.getShort();
            }
            return totalSamples / ch;
        }
    }

    private void ensureRawAudioScratch(int needed) {
        if (rawAudioScratch.length < needed) {
            rawAudioScratch = new short[needed];
        }
    }

    private void ensureFifoCapacity(int neededTotalShorts) {
        if (audioFifo.length < neededTotalShorts) {
            int newCap = Math.max(neededTotalShorts, audioFifo.length * 2);
            audioFifo = Arrays.copyOf(audioFifo, newCap);
        }
    }

    private void resampleAndPushAudio(short[] src, int srcFrames) {
        if (srcFrames <= 0) return;

        // Same rate fast path
        if (audioSrcRate == targetAudioRate) {
            ensureFifoCapacity(audioFifoCount + srcFrames * targetAudioChannels);
            for (int f = 0; f < srcFrames; f++) {
                appendMixedFrame(src, f);
            }
            return;
        }

        final double step = (double) audioSrcRate / (double) targetAudioRate;
        int maxOutFrames = (int) Math.ceil((srcFrames + 2) / step) + 4;
        ensureFifoCapacity(audioFifoCount + maxOutFrames * targetAudioChannels);

        // If first chunk, seed prevFrame cleanly
        if (!hasAudioPrevFrame) {
            fillMixedFrame(src, 0, audioPrevFrame);
            hasAudioPrevFrame = true;
        }

        while (audioResamplePos < srcFrames) {
            int idx0 = (int) Math.floor(audioResamplePos);
            double frac = audioResamplePos - idx0;
            int idx1 = idx0 + 1;
            if (idx1 >= srcFrames) break; // wait for next boundary sample from subsequent block

            for (int ch = 0; ch < targetAudioChannels; ch++) {
                short s0 = (idx0 < 0) ? audioPrevFrame[ch] : readMixedSample(src, idx0, ch);
                short s1 = readMixedSample(src, idx1, ch);
                int interp = (int) Math.round(s0 + (s1 - s0) * frac);
                if (interp < -32768) interp = -32768;
                else if (interp > 32767) interp = 32767;
                audioFifo[audioFifoCount++] = (short) interp;
            }
            audioResamplePos += step;
        }

        fillMixedFrame(src, srcFrames - 1, audioPrevFrame);
        audioResamplePos -= (srcFrames - 1);
        if (audioResamplePos < -1.0) audioResamplePos = 0.0;
    }

    private short readMixedSample(short[] src, int frameIdx, int outCh) {
        int base = frameIdx * audioSrcChannels;
        if (audioSrcChannels == targetAudioChannels) {
            return src[base + outCh];
        }
        if (targetAudioChannels == 1) {
            int sum = 0;
            for (int c = 0; c < audioSrcChannels; c++) sum += src[base + c];
            return (short) (sum / audioSrcChannels);
        }
        if (audioSrcChannels == 1) {
            return src[base];
        }
        return (outCh < audioSrcChannels) ? src[base + outCh] : src[base + (outCh % audioSrcChannels)];
    }

    private void appendMixedFrame(short[] src, int frameIdx) {
        for (int c = 0; c < targetAudioChannels; c++) {
            audioFifo[audioFifoCount++] = readMixedSample(src, frameIdx, c);
        }
    }

    private void fillMixedFrame(short[] src, int frameIdx, short[] dstFrame) {
        for (int c = 0; c < targetAudioChannels; c++) {
            dstFrame[c] = readMixedSample(src, frameIdx, c);
        }
    }

    /**
     * Decodes and scales the next output video frame at target FPS cadence into {@code yPlane/cbPlane/crPlane}.
     * Returns false at natural end of video stream.
     */
    public boolean readNextVideoFrame(byte[] yPlane, byte[] cbPlane, byte[] crPlane) {
        if (!hasVideoStream || videoCodec == null || videoExtractor == null) {
            return false;
        }

        final long targetPtsUs = (outFrameIndex * 1_000_000L * fpsDen) / fpsNum;
        final long frameStepUs = (1_000_000L * fpsDen) / fpsNum;

        // If we already decoded ahead past targetPtsUs + half frame, reuse held frame cleanly
        if (hasDecodedFrame && lastDecodedPtsUs > targetPtsUs + (frameStepUs >> 1)) {
            copyHeldFrame(yPlane, cbPlane, crPlane);
            outFrameIndex++;
            return true;
        }

        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        while (!videoCodecEos) {
            if (!videoExtractorEos) {
                int inIdx = videoCodec.dequeueInputBuffer(5000);
                if (inIdx >= 0) {
                    ByteBuffer inBuf = videoCodec.getInputBuffer(inIdx);
                    if (inBuf != null) {
                        int sz = videoExtractor.readSampleData(inBuf, 0);
                        if (sz < 0) {
                            videoCodec.queueInputBuffer(inIdx, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                            videoExtractorEos = true;
                        } else {
                            long pts = Math.max(0L, videoExtractor.getSampleTime());
                            videoCodec.queueInputBuffer(inIdx, 0, sz, pts, 0);
                            videoExtractor.advance();
                        }
                    }
                }
            }

            int outIdx = videoCodec.dequeueOutputBuffer(info, 5000);
            if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                MediaFormat outFmt = videoCodec.getOutputFormat();
                if (outFmt.containsKey(MediaFormat.KEY_WIDTH)) {
                    srcVideoWidth = outFmt.getInteger(MediaFormat.KEY_WIDTH);
                }
                if (outFmt.containsKey(MediaFormat.KEY_HEIGHT)) {
                    srcVideoHeight = outFmt.getInteger(MediaFormat.KEY_HEIGHT);
                }
                if (outFmt.containsKey(MediaFormat.KEY_COLOR_FORMAT)) {
                    videoColorFormat = outFmt.getInteger(MediaFormat.KEY_COLOR_FORMAT);
                }
                videoStride = outFmt.containsKey(MediaFormat.KEY_STRIDE)
                        ? outFmt.getInteger(MediaFormat.KEY_STRIDE) : srcVideoWidth;
                videoSliceHeight = outFmt.containsKey(MediaFormat.KEY_SLICE_HEIGHT)
                        ? outFmt.getInteger(MediaFormat.KEY_SLICE_HEIGHT) : srcVideoHeight;
                lutInitialized = false;
            } else if (outIdx >= 0) {
                boolean eos = (info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0;
                if (info.size > 0) {
                    boolean dropFrame = hasDecodedFrame && (info.presentationTimeUs + (frameStepUs >> 1) < targetPtsUs) && !eos;
                    if (!dropFrame) {
                        extractAndScaleVideoFrame(outIdx, info);
                        lastDecodedPtsUs = info.presentationTimeUs;
                        hasDecodedFrame = true;
                    }
                }
                videoCodec.releaseOutputBuffer(outIdx, false);
                if (eos) {
                    videoCodecEos = true;
                }
                if (hasDecodedFrame && lastDecodedPtsUs + (frameStepUs >> 1) >= targetPtsUs) {
                    copyHeldFrame(yPlane, cbPlane, crPlane);
                    outFrameIndex++;
                    return true;
                }
            }
        }

        if (hasDecodedFrame && targetPtsUs <= lastDecodedPtsUs + frameStepUs) {
            copyHeldFrame(yPlane, cbPlane, crPlane);
            outFrameIndex++;
            return true;
        }
        return false;
    }

    private void extractAndScaleVideoFrame(int outIdx, MediaCodec.BufferInfo info) {
        Image image = null;
        try {
            image = videoCodec.getOutputImage(outIdx);
        } catch (IllegalStateException ignored) {
        }

        if (image != null) {
            try {
                Image.Plane[] planes = image.getPlanes();
                if (planes.length >= 3) {
                    scaleFromImagePlanes(image.getWidth(), image.getHeight(), planes[0], planes[1], planes[2]);
                    return;
                }
            } finally {
                image.close();
            }
        }

        // Fallback via ByteBuffer NV12 / I420 layout
        ByteBuffer outBuf = videoCodec.getOutputBuffer(outIdx);
        if (outBuf != null) {
            outBuf.position(info.offset);
            outBuf.limit(info.offset + info.size);
            scaleFromByteBuffer(outBuf, srcVideoWidth, srcVideoHeight);
        }
    }

    private void ensureScalingLut(int srcW, int srcH) {
        if (lutInitialized && lutSrcW == srcW && lutSrcH == srcH && lutRot == srcVideoRotation) {
            return;
        }
        lutSrcW = srcW;
        lutSrcH = srcH;
        lutRot = srcVideoRotation;

        int effW = (srcVideoRotation == 90 || srcVideoRotation == 270) ? srcH : srcW;
        int effH = (srcVideoRotation == 90 || srcVideoRotation == 270) ? srcW : srcH;

        if (ignoreAspectRatio || effW <= 0 || effH <= 0) {
            drawX0 = 0;
            drawY0 = 0;
            drawW = targetWidth;
            drawH = targetHeight;
        } else {
            double srcAspect = (double) effW / (double) effH;
            double dstAspect = (double) targetWidth / (double) targetHeight;
            if (srcAspect > dstAspect) {
                drawW = targetWidth;
                drawH = Math.max(2, ((int) Math.round(targetWidth / srcAspect)) & ~1);
                drawX0 = 0;
                drawY0 = ((targetHeight - drawH) >> 1) & ~1;
            } else {
                drawH = targetHeight;
                drawW = Math.max(2, ((int) Math.round(targetHeight * srcAspect)) & ~1);
                drawX0 = ((targetWidth - drawW) >> 1) & ~1;
                drawY0 = 0;
            }
        }

        lumaSrcX = new int[drawW];
        lumaSrcY = new int[drawH];
        for (int dx = 0; dx < drawW; dx++) {
            lumaSrcX[dx] = Math.min(effW - 1, (dx * effW) / Math.max(1, drawW));
        }
        for (int dy = 0; dy < drawH; dy++) {
            lumaSrcY[dy] = Math.min(effH - 1, (dy * effH) / Math.max(1, drawH));
        }

        int cDrawW = drawW >> 1;
        int cDrawH = drawH >> 1;
        chromaSrcX = new int[cDrawW];
        chromaSrcY = new int[cDrawH];
        for (int cx = 0; cx < cDrawW; cx++) {
            chromaSrcX[cx] = Math.min((effW >> 1) - 1, (cx * (effW >> 1)) / Math.max(1, cDrawW));
        }
        for (int cy = 0; cy < cDrawH; cy++) {
            chromaSrcY[cy] = Math.min((effH >> 1) - 1, (cy * (effH >> 1)) / Math.max(1, cDrawH));
        }

        fillBlackYuv(heldY, heldCb, heldCr);
        lutInitialized = true;
    }

    private void scaleFromImagePlanes(int srcW, int srcH, Image.Plane yP, Image.Plane uP, Image.Plane vP) {
        ensureScalingLut(srcW, srcH);

        ByteBuffer yBuf = yP.getBuffer();
        ByteBuffer uBuf = uP.getBuffer();
        ByteBuffer vBuf = vP.getBuffer();

        int yRowStride = yP.getRowStride();
        int yPixStride = yP.getPixelStride();
        int uRowStride = uP.getRowStride();
        int uPixStride = uP.getPixelStride();
        int vRowStride = vP.getRowStride();
        int vPixStride = vP.getPixelStride();

        int yBase = yBuf.position();
        int uBase = uBuf.position();
        int vBase = vBuf.position();

        // Luma pass
        for (int dy = 0; dy < drawH; dy++) {
            int ey = lumaSrcY[dy];
            int dstRow = (drawY0 + dy) * targetWidth + drawX0;
            if (srcVideoRotation == 0) {
                int srcRowOff = yBase + ey * yRowStride;
                if (yPixStride == 1) {
                    for (int dx = 0; dx < drawW; dx++) {
                        heldY[dstRow + dx] = yBuf.get(srcRowOff + lumaSrcX[dx]);
                    }
                } else {
                    for (int dx = 0; dx < drawW; dx++) {
                        heldY[dstRow + dx] = yBuf.get(srcRowOff + lumaSrcX[dx] * yPixStride);
                    }
                }
            } else {
                for (int dx = 0; dx < drawW; dx++) {
                    int ex = lumaSrcX[dx];
                    int sx, sy;
                    if (srcVideoRotation == 90) {
                        sx = ey;
                        sy = srcH - 1 - ex;
                    } else if (srcVideoRotation == 180) {
                        sx = srcW - 1 - ex;
                        sy = srcH - 1 - ey;
                    } else { // 270
                        sx = srcW - 1 - ey;
                        sy = ex;
                    }
                    heldY[dstRow + dx] = yBuf.get(yBase + sy * yRowStride + sx * yPixStride);
                }
            }
        }

        // Chroma 4:2:0 pass
        int cTargetW = targetWidth >> 1;
        int cx0 = drawX0 >> 1;
        int cy0 = drawY0 >> 1;
        int cDrawW = drawW >> 1;
        int cDrawH = drawH >> 1;
        int cSrcW = srcW >> 1;
        int cSrcH = srcH >> 1;

        for (int dy = 0; dy < cDrawH; dy++) {
            int ey = chromaSrcY[dy];
            int dstRow = (cy0 + dy) * cTargetW + cx0;
            if (srcVideoRotation == 0) {
                int uRowOff = uBase + ey * uRowStride;
                int vRowOff = vBase + ey * vRowStride;
                for (int dx = 0; dx < cDrawW; dx++) {
                    int ex = chromaSrcX[dx];
                    heldCb[dstRow + dx] = uBuf.get(uRowOff + ex * uPixStride);
                    heldCr[dstRow + dx] = vBuf.get(vRowOff + ex * vPixStride);
                }
            } else {
                for (int dx = 0; dx < cDrawW; dx++) {
                    int ex = chromaSrcX[dx];
                    int sx, sy;
                    if (srcVideoRotation == 90) {
                        sx = ey;
                        sy = cSrcH - 1 - ex;
                    } else if (srcVideoRotation == 180) {
                        sx = cSrcW - 1 - ex;
                        sy = cSrcH - 1 - ey;
                    } else {
                        sx = cSrcW - 1 - ey;
                        sy = ex;
                    }
                    heldCb[dstRow + dx] = uBuf.get(uBase + sy * uRowStride + sx * uPixStride);
                    heldCr[dstRow + dx] = vBuf.get(vBase + sy * vRowStride + sx * vPixStride);
                }
            }
        }
    }

    private void scaleFromByteBuffer(ByteBuffer buf, int srcW, int srcH) {
        ensureScalingLut(srcW, srcH);
        int base = buf.position();
        int stride = Math.max(srcW, videoStride);
        int sliceH = Math.max(srcH, videoSliceHeight);
        int uvStart = base + stride * sliceH;
        boolean semiPlanar = (videoColorFormat == MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420SemiPlanar);

        for (int dy = 0; dy < drawH; dy++) {
            int sy = lumaSrcY[dy];
            int dstRow = (drawY0 + dy) * targetWidth + drawX0;
            int srcRow = base + sy * stride;
            for (int dx = 0; dx < drawW; dx++) {
                heldY[dstRow + dx] = buf.get(srcRow + lumaSrcX[dx]);
            }
        }

        int cTargetW = targetWidth >> 1;
        int cx0 = drawX0 >> 1;
        int cy0 = drawY0 >> 1;
        int cDrawW = drawW >> 1;
        int cDrawH = drawH >> 1;
        int cStride = stride >> 1;
        int vPlaneStart = uvStart + cStride * (sliceH >> 1);

        for (int dy = 0; dy < cDrawH; dy++) {
            int cy = chromaSrcY[dy];
            int dstRow = (cy0 + dy) * cTargetW + cx0;
            if (semiPlanar) {
                int uvRow = uvStart + cy * stride;
                for (int dx = 0; dx < cDrawW; dx++) {
                    int cx = chromaSrcX[dx] << 1;
                    heldCb[dstRow + dx] = buf.get(uvRow + cx);
                    heldCr[dstRow + dx] = buf.get(uvRow + cx + 1);
                }
            } else {
                int uRow = uvStart + cy * cStride;
                int vRow = vPlaneStart + cy * cStride;
                for (int dx = 0; dx < cDrawW; dx++) {
                    int cx = chromaSrcX[dx];
                    heldCb[dstRow + dx] = buf.get(uRow + cx);
                    heldCr[dstRow + dx] = buf.get(vRow + cx);
                }
            }
        }
    }

    private void copyHeldFrame(byte[] yPlane, byte[] cbPlane, byte[] crPlane) {
        System.arraycopy(heldY, 0, yPlane, 0, heldY.length);
        System.arraycopy(heldCb, 0, cbPlane, 0, heldCb.length);
        System.arraycopy(heldCr, 0, crPlane, 0, heldCr.length);
    }

    private static void fillBlackYuv(byte[] yPlane, byte[] cbPlane, byte[] crPlane) {
        Arrays.fill(yPlane, (byte) 16);
        Arrays.fill(cbPlane, (byte) 128);
        Arrays.fill(crPlane, (byte) 128);
    }

    @Override
    public void close() {
        if (wavReader != null) {
            try {
                wavReader.close();
            } catch (IOException ignored) {
            }
            wavReader = null;
        }
        if (videoCodec != null) {
            try { videoCodec.stop(); } catch (Exception ignored) {}
            try { videoCodec.release(); } catch (Exception ignored) {}
            videoCodec = null;
        }
        if (videoExtractor != null) {
            try { videoExtractor.release(); } catch (Exception ignored) {}
            videoExtractor = null;
        }
        if (audioCodec != null) {
            try { audioCodec.stop(); } catch (Exception ignored) {}
            try { audioCodec.release(); } catch (Exception ignored) {}
            audioCodec = null;
        }
        if (audioExtractor != null) {
            try { audioExtractor.release(); } catch (Exception ignored) {}
            audioExtractor = null;
        }
    }

    /**
     * Pure-Java RIFF/WAV streaming reader supporting 8/16/24/32-bit PCM & IEEE float WAV files.
     * Also enables JVM unit testing without Android framework dependencies.
     */
    public static final class WavPcmReader implements Closeable {
        private final InputStream in;
        public final int audioFormat;
        public final int channels;
        public final int sampleRate;
        public final int bitsPerSample;
        public final long dataSize;
        private long bytesRead = 0;
        private final byte[] byteBuf = new byte[16384];

        public WavPcmReader(File file) throws IOException {
            this.in = new BufferedInputStream(new FileInputStream(file), 65536);
            byte[] riff = readFully(12);
            if (riff == null || riff[0] != 'R' || riff[1] != 'I' || riff[2] != 'F' || riff[3] != 'F'
                    || riff[8] != 'W' || riff[9] != 'A' || riff[10] != 'V' || riff[11] != 'E') {
                close();
                throw new IOException("Invalid RIFF/WAVE header");
            }

            int fmt = 0;
            int ch = 0;
            int sr = 0;
            int bps = 0;
            long dSize = -1;
            byte[] chunkHdr = new byte[8];

            while (true) {
                int r = readUpTo(chunkHdr, 8);
                if (r < 8) {
                    close();
                    throw new IOException("Missing WAV data chunk");
                }
                int chunkSize = le32(chunkHdr, 4);
                if (chunkHdr[0] == 'f' && chunkHdr[1] == 'm' && chunkHdr[2] == 't' && chunkHdr[3] == ' ') {
                    byte[] fmtBuf = readFully(Math.min(chunkSize, 64));
                    if (fmtBuf == null || fmtBuf.length < 16) {
                        close();
                        throw new IOException("Truncated WAV fmt chunk");
                    }
                    fmt = le16(fmtBuf, 0);
                    ch = le16(fmtBuf, 2);
                    sr = le32(fmtBuf, 4);
                    bps = le16(fmtBuf, 14);
                    if (fmt == 0xFFFE && fmtBuf.length >= 26) {
                        fmt = le16(fmtBuf, 24);
                    }
                    int leftover = chunkSize - fmtBuf.length + (chunkSize & 1);
                    skipBytesExact(leftover);
                } else if (chunkHdr[0] == 'd' && chunkHdr[1] == 'a' && chunkHdr[2] == 't' && chunkHdr[3] == 'a') {
                    dSize = Integer.toUnsignedLong(chunkSize);
                    break;
                } else {
                    skipBytesExact(chunkSize + (chunkSize & 1));
                }
            }

            if ((fmt != 1 && fmt != 3) || ch <= 0 || sr <= 0 || (bps != 8 && bps != 16 && bps != 24 && bps != 32)) {
                close();
                throw new IOException("Unsupported WAV encoding fmt=" + fmt + " ch=" + ch + " sr=" + sr + " bps=" + bps);
            }

            this.audioFormat = fmt;
            this.channels = ch;
            this.sampleRate = sr;
            this.bitsPerSample = bps;
            this.dataSize = dSize;
        }

        public long getDurationUs() {
            int frameBytes = channels * (bitsPerSample >> 3);
            if (frameBytes <= 0 || sampleRate <= 0 || dataSize <= 0) return -1L;
            long totalFrames = dataSize / frameBytes;
            return (totalFrames * 1_000_000L) / sampleRate;
        }

        public boolean isEof() {
            return bytesRead >= dataSize;
        }

        public int readFrames(short[] dst, int expectedChannels) throws IOException {
            if (bytesRead >= dataSize) return 0;
            int bytesPerSample = bitsPerSample >> 3;
            int frameBytes = expectedChannels * bytesPerSample;
            long remainingData = dataSize - bytesRead;
            int maxFramesInDst = dst.length / expectedChannels;
            int maxFramesInBuf = byteBuf.length / frameBytes;
            int framesToRead = (int) Math.min(Math.min(maxFramesInDst, maxFramesInBuf), remainingData / frameBytes);
            if (framesToRead <= 0) {
                bytesRead = dataSize;
                return 0;
            }

            int wantBytes = framesToRead * frameBytes;
            int got = readUpTo(byteBuf, wantBytes);
            if (got <= 0) {
                bytesRead = dataSize;
                return 0;
            }
            bytesRead += got;
            int gotSamples = got / bytesPerSample;
            if (bitsPerSample == 8) {
                for (int i = 0; i < gotSamples; i++) {
                    dst[i] = (short) (((byteBuf[i] & 0xFF) - 128) << 8);
                }
            } else if (bitsPerSample == 16) {
                for (int i = 0, b = 0; i < gotSamples; i++, b += 2) {
                    dst[i] = (short) ((byteBuf[b] & 0xFF) | (byteBuf[b + 1] << 8));
                }
            } else if (bitsPerSample == 24) {
                for (int i = 0, b = 0; i < gotSamples; i++, b += 3) {
                    int s24 = ((byteBuf[b] & 0xFF) << 8) | ((byteBuf[b + 1] & 0xFF) << 16) | (byteBuf[b + 2] << 24);
                    dst[i] = (short) (s24 >> 16);
                }
            } else { // 32-bit
                if (audioFormat == 3) {
                    for (int i = 0, b = 0; i < gotSamples; i++, b += 4) {
                        int bits = le32(byteBuf, b);
                        int v = Math.round(Float.intBitsToFloat(bits) * 32767.0f);
                        if (v < -32768) v = -32768;
                        else if (v > 32767) v = 32767;
                        dst[i] = (short) v;
                    }
                } else {
                    for (int i = 0, b = 0; i < gotSamples; i++, b += 4) {
                        int s32 = le32(byteBuf, b);
                        dst[i] = (short) (s32 >> 16);
                    }
                }
            }
            return gotSamples / expectedChannels;
        }

        private byte[] readFully(int len) throws IOException {
            byte[] b = new byte[len];
            int n = readUpTo(b, len);
            return (n == len) ? b : null;
        }

        private int readUpTo(byte[] dst, int len) throws IOException {
            int off = 0;
            while (off < len) {
                int r = in.read(dst, off, len - off);
                if (r < 0) break;
                off += r;
            }
            return off;
        }

        private void skipBytesExact(long n) throws IOException {
            while (n > 0) {
                long skipped = in.skip(n);
                if (skipped > 0) {
                    n -= skipped;
                } else {
                    if (in.read() < 0) break;
                    n--;
                }
            }
        }

        private static int le16(byte[] b, int off) {
            return (b[off] & 0xFF) | ((b[off + 1] & 0xFF) << 8);
        }

        private static int le32(byte[] b, int off) {
            return (b[off] & 0xFF)
                    | ((b[off + 1] & 0xFF) << 8)
                    | ((b[off + 2] & 0xFF) << 16)
                    | ((b[off + 3] & 0xFF) << 24);
        }

        @Override
        public void close() throws IOException {
            in.close();
        }
    }
}
