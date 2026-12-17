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
    fun strVideoQuality_onlyHasHighAndMedium() {
        val values = StrVideoQuality.entries
        assertEquals(2, values.size)
        assertEquals(listOf(StrVideoQuality.HIGH, StrVideoQuality.MEDIUM), values)
        assertEquals(PsxAvEncNative.VIDEO_QUALITY_HIGH, StrVideoQuality.HIGH.nativeMode)
        assertEquals(PsxAvEncNative.VIDEO_QUALITY_MEDIUM, StrVideoQuality.MEDIUM.nativeMode)
        assertTrue(values.none { it.name.equals("LOW", ignoreCase = true) })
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
}
