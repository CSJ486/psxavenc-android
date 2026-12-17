package com.example

import com.example.model.AviVideoCodec
import com.example.model.BsVideoCodec
import com.example.model.ConverterConfig
import com.example.model.ConverterMode
import com.example.model.EncoderConfig
import com.example.model.PsxFormat
import com.example.model.SpuLoopMode
import com.example.model.StrVideoQuality
import com.example.nativebridge.PsxAvEncNative
import com.example.viewmodel.MainViewModel
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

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
    fun strVideoQuality_includesAutoHighMediumAndLowQ8() {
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
        assertTrue(StrVideoQuality.AUTO.subtitle.contains("q1–q8"))
        assertTrue(StrVideoQuality.LOW.subtitle.contains("q8"))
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
    fun psxEngine_containsBothStandardAndHdEngines() {
        val engines = com.example.model.PsxEngine.entries
        assertEquals(2, engines.size)
        assertEquals(listOf(com.example.model.PsxEngine.PSXAVENC, com.example.model.PsxEngine.PSXAVENC_HD), engines)

        val standard = com.example.model.PsxEngine.PSXAVENC
        assertEquals("psxavenc", standard.id)
        assertEquals("psxavenc", standard.shortName)
        assertEquals("libpsxavenc.so", standard.libraryFileName)
        assertEquals("psxavenc (libpsxavenc.so)", standard.displayName)

        val hd = com.example.model.PsxEngine.PSXAVENC_HD
        assertEquals("psxavenc-hd", hd.id)
        assertEquals("psxavenc-hd", hd.shortName)
        assertEquals("libpsxavenc_hd.so", hd.libraryFileName)
        assertEquals("psxavenc-hd (libpsxavenc_hd.so)", hd.displayName)

        assertEquals(com.example.model.PsxEngine.PSXAVENC, com.example.model.PsxEngine.fromId("psxavenc"))
        assertEquals(com.example.model.PsxEngine.PSXAVENC_HD, com.example.model.PsxEngine.fromId("psxavenc-hd"))
        assertEquals(com.example.model.PsxEngine.PSXAVENC, com.example.model.PsxEngine.fromId("unknown"))
    }

    @Test
    fun psxAvEncNative_dispatchesBetweenEngines() {
        PsxAvEncNative.activeEngine = com.example.model.PsxEngine.PSXAVENC
        assertEquals(com.example.model.PsxEngine.PSXAVENC, PsxAvEncNative.activeEngine)
        assertEquals(com.example.model.PsxEngine.PSXAVENC, PsxAvEncNative.getBridge().engine)

        PsxAvEncNative.activeEngine = com.example.model.PsxEngine.PSXAVENC_HD
        assertEquals(com.example.model.PsxEngine.PSXAVENC_HD, PsxAvEncNative.activeEngine)
        assertEquals(com.example.model.PsxEngine.PSXAVENC_HD, PsxAvEncNative.getBridge().engine)

        // Reset to default
        PsxAvEncNative.activeEngine = com.example.model.PsxEngine.PSXAVENC
    }
}

