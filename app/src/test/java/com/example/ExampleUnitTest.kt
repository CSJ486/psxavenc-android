package com.example

import com.example.model.AviVideoCodec
import com.example.model.BsVideoCodec
import com.example.model.ConverterConfig
import com.example.model.ConverterMode
import com.example.model.EncoderConfig
import com.example.model.PsxFormat
import com.example.model.SpuLoopMode
import com.example.model.StrVideoQuality
import com.example.model.VideoTune
import com.example.jpsxdec.JpsxdecAdpcmEncoder
import com.example.jpsxdec.JpsxdecCdSectorBuilder
import com.example.jpsxdec.JpsxdecEngineRunner
import com.example.jpsxdec.JpsxdecMdecEncoder
import com.example.model.PsxEngine
import com.example.nativebridge.PsxAvEncNative
import com.example.viewmodel.MainViewModel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.File
import java.io.FileOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs
import kotlin.math.sin

class ExampleUnitTest {
    @Test
    fun psxFormat_includesAllUpstreamAndHdFormats() {
        assertEquals(13, PsxFormat.entries.size)
        val cliNames = PsxFormat.entries.map { it.cliName }.toSet()
        assertTrue(
            cliNames.containsAll(
                listOf("str2cd", "str2", "strcd", "str", "strv", "sbs2", "sbs", "xacd", "xa", "vag", "vagi", "spu", "spui"),
            ),
        )
        assertFalse(PsxFormat.STRV.hasAudio)
        assertTrue(PsxFormat.STRV.hasVideo)
        assertTrue(PsxFormat.STR2CD.isHdWholeFrame)
        assertFalse(PsxFormat.STRCD.isHdWholeFrame)
    }

    @Test
    fun strVideoQuality_includesCrispAutoHighMediumAndCompactPresets() {
        val values = StrVideoQuality.entries
        assertEquals(4, values.size)
        assertEquals(
            listOf(StrVideoQuality.AUTO, StrVideoQuality.HIGH, StrVideoQuality.MEDIUM, StrVideoQuality.LOW),
            values,
        )
        assertEquals(PsxAvEncNative.VIDEO_QUALITY_AUTO, StrVideoQuality.AUTO.nativeMode)
        assertEquals(PsxAvEncNative.VIDEO_QUALITY_HIGH, StrVideoQuality.HIGH.nativeMode)
        assertEquals(PsxAvEncNative.VIDEO_QUALITY_MEDIUM, StrVideoQuality.MEDIUM.nativeMode)
        assertEquals(PsxAvEncNative.VIDEO_QUALITY_LOW, StrVideoQuality.LOW.nativeMode)
        assertTrue(StrVideoQuality.AUTO.subtitle.contains("q1–q4"))
        assertTrue(StrVideoQuality.LOW.subtitle.contains("q3"))
    }

    @Test
    fun videoTune_matchesNativeConstants() {
        assertEquals(listOf(VideoTune.BALANCED, VideoTune.CRISP, VideoTune.COMPACT), VideoTune.entries)
        assertEquals(PsxAvEncNative.VIDEO_TUNE_BALANCED, VideoTune.BALANCED.nativeMode)
        assertEquals(PsxAvEncNative.VIDEO_TUNE_CRISP, VideoTune.CRISP.nativeMode)
        assertEquals(PsxAvEncNative.VIDEO_TUNE_COMPACT, VideoTune.COMPACT.nativeMode)
    }

    @Test
    fun bsVideoCodec_matchesNativeConstants() {
        assertEquals(listOf(BsVideoCodec.V2, BsVideoCodec.V3, BsVideoCodec.V3DC), BsVideoCodec.entries)
        assertEquals(PsxAvEncNative.BS_CODEC_V2, BsVideoCodec.V2.nativeMode)
        assertEquals(PsxAvEncNative.BS_CODEC_V3, BsVideoCodec.V3.nativeMode)
        assertEquals(PsxAvEncNative.BS_CODEC_V3DC, BsVideoCodec.V3DC.nativeMode)
    }

    @Test
    fun encoderConfig_defaultsAndUpstreamOptionsValidation() {
        val defaultCfg = EncoderConfig()
        assertEquals(PsxFormat.STR2CD, defaultCfg.format)
        assertEquals(StrVideoQuality.HIGH, defaultCfg.videoQuality)
        assertEquals(BsVideoCodec.V2, defaultCfg.videoCodec)
        assertEquals(VideoTune.BALANCED, defaultCfg.videoTune)
        assertTrue(defaultCfg.turboMultiCore)
        assertEquals(0x8001, defaultCfg.strVideoId)
        assertNull(defaultCfg.validate())

        val strV3Cfg = defaultCfg.copy(
            format = PsxFormat.STRV,
            videoCodec = BsVideoCodec.V3DC,
            videoFpsNum = 60,
            videoFpsDen = 1,
            strVideoId = 0x8002,
            trailingAudio = true,
        )
        assertNull(strV3Cfg.validate())
        val strvCli = strV3Cfg.toCliPreview("in.mp4", "out.str")
        assertTrue(strvCli.contains("-t strv"))
        assertTrue(strvCli.contains("-v v3dc"))
        assertTrue(strvCli.contains("-r 60"))
        assertTrue(strvCli.contains("-T 0x8002"))
        assertFalse(strvCli.contains(" -X")) // STRV has no audio

        val invalidFps = defaultCfg.copy(videoFpsNum = 61, videoFpsDen = 1)
        assertNotNull(invalidFps.validate())

        val vagCfg = defaultCfg.copy(
            format = PsxFormat.VAG,
            channels = 1,
            frequency = 22050,
            alignment = 64,
            spuLoopMode = SpuLoopMode.MANUAL,
            loopPointMs = 1250,
            noLeadingDummy = true,
        )
        assertNull(vagCfg.validate())
        val vagCli = vagCfg.toCliPreview("sfx.wav", "sfx.vag")
        assertTrue(vagCli.contains("-l 1250"))
        assertTrue(vagCli.contains("-D"))
    }

    @Test
    fun converterConfig_mpeg4AndWavValidation() {
        val mpeg4Cfg = ConverterConfig(
            mode = ConverterMode.STR_TO_AVI,
            aviCodec = AviVideoCodec.MPEG4,
            aviQuality = 3,
            overrideFps = 0,
            audioSampleRate = 48000,
        )
        assertNull(mpeg4Cfg.validate())

        val wavCfg = ConverterConfig(
            mode = ConverterMode.XA_TO_WAV,
            audioSampleRate = 48000,
            wavBitDepth = 24,
        )
        assertNull(wavCfg.validate())
    }

    @Test
    fun mainViewModel_computesFpsAndEstimatedRemainingTime() {
        assertEquals(0.0, MainViewModel.computeEncodingFps(currentFrame = 0L, encodingElapsedMs = 1000L), 0.001)
        assertEquals(30.0, MainViewModel.computeEncodingFps(currentFrame = 150L, encodingElapsedMs = 5000L), 0.001)

        // Frame-based ETA: 100 done of 400 in 4000ms -> 300 remaining = 12000ms
        assertEquals(
            12000L,
            MainViewModel.computeEstimatedRemainingMs(
                percentage = 25f,
                currentFrame = 100L,
                totalFrames = 400L,
                encodingElapsedMs = 4000L,
            ),
        )
        // Percentage fallback when totalFrames unknown: 20% in 2000ms -> 8000ms remaining
        assertEquals(
            8000L,
            MainViewModel.computeEstimatedRemainingMs(
                percentage = 20f,
                currentFrame = 50L,
                totalFrames = 0L,
                encodingElapsedMs = 2000L,
            ),
        )
        // Completed -> 0ms
        assertEquals(
            0L,
            MainViewModel.computeEstimatedRemainingMs(
                percentage = 100f,
                currentFrame = 400L,
                totalFrames = 400L,
                encodingElapsedMs = 10000L,
            ),
        )
    }

    @Test
    fun mainViewModel_adjustsResolutionBetweenHdAndStandardFormats() {
        val hdCfg = EncoderConfig(format = PsxFormat.STR2CD, videoWidth = 720, videoHeight = 416)
        assertEquals(320 to 240, MainViewModel.adjustResolutionForFormat(hdCfg, PsxFormat.STRCD))
        assertEquals(320 to 240, MainViewModel.adjustResolutionForFormat(hdCfg, PsxFormat.STRV))

        val sdCfg = hdCfg.copy(format = PsxFormat.STRCD, videoWidth = 320, videoHeight = 240)
        assertEquals(720 to 416, MainViewModel.adjustResolutionForFormat(sdCfg, PsxFormat.STR2))
    }

    @Test
    fun mainViewModel_deduplicatesBatchOutputFileNames() {
        val used = mutableSetOf<String>()
        assertEquals("intro.str", MainViewModel.buildBatchOutputFileName("intro.mp4", PsxFormat.STRCD, used))
        assertEquals("intro_(2).str", MainViewModel.buildBatchOutputFileName("intro.mkv", PsxFormat.STRCD, used))
        assertEquals("outro.str", MainViewModel.buildBatchOutputFileName("outro.avi", PsxFormat.STRV, used))
    }

    @Test
    fun mainViewModel_computesBitrateAndStreamBudgetAdvisor() {
        assertEquals(0.0, MainViewModel.computeOutputBitrateKbps(0L, 1000L), 0.001)
        assertEquals(2000.0, MainViewModel.computeOutputBitrateKbps(250_000L, 1000L), 0.001)

        val stdCdHighRes = EncoderConfig(format = PsxFormat.STRCD, videoWidth = 720, videoHeight = 416)
        val highPressure = MainViewModel.estimateStreamBudgetSummary(stdCdHighRes)
        assertTrue(highPressure.isHighPressureForCd)
        assertTrue(highPressure.approxKbps > 2000.0)
        assertTrue(highPressure.summaryLine.contains("MB/min"))

        val hdCompact = EncoderConfig(
            format = PsxFormat.STR2CD,
            videoWidth = 320,
            videoHeight = 240,
            videoQuality = StrVideoQuality.LOW,
            videoTune = VideoTune.COMPACT,
        )
        val hdBalanced = hdCompact.copy(videoQuality = StrVideoQuality.HIGH, videoTune = VideoTune.CRISP)
        val compactEst = MainViewModel.estimateStreamBudgetSummary(hdCompact)
        val crispEst = MainViewModel.estimateStreamBudgetSummary(hdBalanced)
        assertFalse(compactEst.isHighPressureForCd)
        assertTrue(compactEst.approxMbPerMinute < crispEst.approxMbPerMinute)
    }

    @Test
    fun psxEngine_containsStandardHdAndJpsxdecEngines() {
        val engines = PsxEngine.entries
        assertEquals(3, engines.size)
        assertEquals(listOf(PsxEngine.PSXAVENC, PsxEngine.PSXAVENC_HD, PsxEngine.JPSXDEC), engines)

        val standard = PsxEngine.PSXAVENC
        assertEquals("psxavenc", standard.id)
        assertEquals("psxavenc", standard.shortName)
        assertEquals("libpsxavenc.so", standard.libraryFileName)
        assertEquals("psxavenc (libpsxavenc.so)", standard.displayName)

        val hd = PsxEngine.PSXAVENC_HD
        assertEquals("psxavenc-hd", hd.id)
        assertEquals("psxavenc-hd", hd.shortName)
        assertEquals("libpsxavenc_hd.so", hd.libraryFileName)
        assertEquals("psxavenc-hd (libpsxavenc_hd.so)", hd.displayName)

        val jpsxdec = PsxEngine.JPSXDEC
        assertEquals("jpsxdec", jpsxdec.id)
        assertEquals("jpsxdec", jpsxdec.shortName)
        assertEquals("Pure Java", jpsxdec.libraryFileName)
        assertEquals("jpsxdec (Pure Java)", jpsxdec.displayName)

        assertEquals(PsxEngine.PSXAVENC, PsxEngine.fromId("psxavenc"))
        assertEquals(PsxEngine.PSXAVENC_HD, PsxEngine.fromId("psxavenc-hd"))
        assertEquals(PsxEngine.JPSXDEC, PsxEngine.fromId("jpsxdec"))
        assertEquals(PsxEngine.PSXAVENC, PsxEngine.fromId("unknown"))
    }

    @Test
    fun psxAvEncNative_dispatchesBetweenAllThreeEngines() {
        PsxAvEncNative.activeEngine = PsxEngine.PSXAVENC
        assertEquals(PsxEngine.PSXAVENC, PsxAvEncNative.getBridge().engine)

        PsxAvEncNative.activeEngine = PsxEngine.PSXAVENC_HD
        assertEquals(PsxEngine.PSXAVENC_HD, PsxAvEncNative.getBridge().engine)

        PsxAvEncNative.activeEngine = PsxEngine.JPSXDEC
        assertEquals(PsxEngine.JPSXDEC, PsxAvEncNative.getBridge().engine)
        assertTrue(PsxAvEncNative.isLoaded)
        assertNotNull(PsxAvEncNative.getLibraryInfoSafe())

        // Reset to default
        PsxAvEncNative.activeEngine = PsxEngine.PSXAVENC
    }

    @Test
    fun jpsxdecMdec_encodesValidBsV2V3V3dcFrames() {
        val w = 32
        val h = 32
        val y = ByteArray(w * h)
        val cb = ByteArray((w / 2) * (h / 2))
        val cr = ByteArray((w / 2) * (h / 2))
        for (py in 0 until h) {
            for (px in 0 until w) {
                y[py * w + px] = ((px * 5 + py * 3) and 0xFF).toByte()
            }
        }
        cb.fill(112.toByte())
        cr.fill(144.toByte())

        for (codec in listOf(JpsxdecMdecEncoder.BS_CODEC_V2, JpsxdecMdecEncoder.BS_CODEC_V3, JpsxdecMdecEncoder.BS_CODEC_V3DC)) {
            JpsxdecMdecEncoder(codec, w, h, JpsxdecMdecEncoder.VIDEO_QUALITY_HIGH).use { enc ->
                enc.setFrameMaxSize(2016 * 8)
                assertTrue(enc.encodeFrameBs(y, cb, cr))
                val out = enc.frameOutputBuffer
                assertEquals(0x00.toByte(), out[2])
                assertEquals(0x38.toByte(), out[3])
                val expectedVersion = if (codec == JpsxdecMdecEncoder.BS_CODEC_V2) 2 else 3
                assertEquals(expectedVersion.toByte(), out[6])
                assertTrue(enc.bytesUsed > 8)
                assertEquals(0, enc.bytesUsed % 4)
            }
        }
    }

    @Test
    fun jpsxdecFdct_constantBlockProducesDcOnlyEnergy() {
        val input = DoubleArray(64) { 100.0 }
        val output = DoubleArray(64)
        val temp = DoubleArray(64)
        JpsxdecMdecEncoder.fdct8x8(input, 0, output, 0, temp)
        // DC = 100 * (8 * 23170/65536)^2 ~= 800.0
        assertTrue(abs(output[0] - 800.0) < 0.2)
        for (i in 1 until 64) {
            assertTrue("AC[$i] should be near zero but was ${output[i]}", abs(output[i]) < 0.05)
        }
    }

    @Test
    fun jpsxdecCdSectorBuilder_computesMode2Form1AndForm2Checksums() {
        val builder = JpsxdecCdSectorBuilder()
        val sec1 = ByteArray(2352)
        JpsxdecCdSectorBuilder.initMode2RawHeader(
            sec1, 10, 1, 2,
            JpsxdecCdSectorBuilder.SUBMODE_DATA or JpsxdecCdSectorBuilder.SUBMODE_REALTIME,
            0,
        )
        assertEquals(0x00.toByte(), sec1[0])
        assertEquals(0xFF.toByte(), sec1[1])
        assertEquals(0x02.toByte(), sec1[15])
        builder.rebuildErrorCorrection(sec1, 1)
        // Non-zero EDC or ECC P/Q bytes written after offset 0x818
        var nonZero = false
        for (i in 0x818 until 2352) {
            if (sec1[i].toInt() != 0) {
                nonZero = true
                break
            }
        }
        assertTrue(nonZero)
    }

    @Test
    fun jpsxdecEngineRunner_encodesWavToVagAndXaAndDecodesXaToWav() {
        val wavFile = File.createTempFile("jpsxdec_test_in", ".wav")
        val vagFile = File.createTempFile("jpsxdec_test_out", ".vag")
        val xaFile = File.createTempFile("jpsxdec_test_out", ".xa")
        val decodedWavFile = File.createTempFile("jpsxdec_test_dec", ".wav")
        try {
            writeSineWav(wavFile, sampleRate = 37800, channels = 2, numFrames = 8064)

            val runner = JpsxdecEngineRunner()
            val vagRc = runner.encode(
                wavFile.absolutePath, vagFile.absolutePath, "vag",
                true, 1, 0, 2, 1, 22050, 4, 0, 16, false,
                320, 240, 15, 1, false, 0, 0, 0x8001,
                false, -1, false, false, null,
            )
            assertEquals(JpsxdecEngineRunner.STATUS_OK, vagRc)
            val vagBytes = vagFile.readBytes()
            assertTrue(vagBytes.size >= 48 + 32)
            assertEquals('V'.code.toByte(), vagBytes[0])
            assertEquals('A'.code.toByte(), vagBytes[1])
            assertEquals('G'.code.toByte(), vagBytes[2])
            assertEquals('p'.code.toByte(), vagBytes[3])

            val xaRc = runner.encode(
                wavFile.absolutePath, xaFile.absolutePath, "xa",
                true, 1, 0, 2, 2, 37800, 4, 0, 2048, false,
                320, 240, 15, 1, false, 0, 0, 0x8001,
                false, -1, false, false, null,
            )
            assertEquals(JpsxdecEngineRunner.STATUS_OK, xaRc)
            assertTrue(xaFile.length() >= 2336 * 2)
            assertEquals(0L, xaFile.length() % 2336L)

            val decRc = runner.convertXaToWav(xaFile.absolutePath, decodedWavFile.absolutePath, -1, -1, null)
            assertEquals(JpsxdecEngineRunner.STATUS_OK, decRc)
            assertTrue(decodedWavFile.length() > 44)
        } finally {
            wavFile.delete()
            vagFile.delete()
            xaFile.delete()
            decodedWavFile.delete()
        }
    }

    private fun writeSineWav(file: File, sampleRate: Int, channels: Int, numFrames: Int) {
        val dataBytes = numFrames * channels * 2
        val buf = ByteBuffer.allocate(44 + dataBytes).order(ByteOrder.LITTLE_ENDIAN)
        buf.put("RIFF".toByteArray())
        buf.putInt(36 + dataBytes)
        buf.put("WAVE".toByteArray())
        buf.put("fmt ".toByteArray())
        buf.putInt(16)
        buf.putShort(1) // PCM
        buf.putShort(channels.toShort())
        buf.putInt(sampleRate)
        buf.putInt(sampleRate * channels * 2)
        buf.putShort((channels * 2).toShort())
        buf.putShort(16)
        buf.put("data".toByteArray())
        buf.putInt(dataBytes)
        for (i in 0 until numFrames) {
            val s = (sin(2.0 * Math.PI * 440.0 * i / sampleRate) * 16000.0).toInt().toShort()
            for (c in 0 until channels) {
                buf.putShort(s)
            }
        }
        FileOutputStream(file).use { it.write(buf.array()) }
    }
}

