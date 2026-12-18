/*
JNI bridge for libpsxavenc.so (PSXAVEnc Android NDK port)
Handles thread-safe JavaVM attachment, atomic cancellation, real progress callbacks,
and local reference cleanup inside encoding loops.
*/

#include <jni.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <android/log.h>

#if defined(PSXAVENC_BUILD_HD)
#include "psxavenc-hd/psxavenc/common.h"
#else
#include "psxavenc/common.h"
#endif
#include "psxavenc/psx_converter.h"

#define JNI_LOG_TAG "psxavenc-jni"

static JavaVM *g_jvm = NULL;
static atomic_bool g_cancel_flag = ATOMIC_VAR_INIT(false);

typedef struct {
	JavaVM *jvm;
	jobject callback_global;
	jmethodID on_progress_mid;
	jmethodID on_log_mid;
} jni_callback_ctx_t;

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved)
{
	(void)reserved;
	g_jvm = vm;
	return JNI_VERSION_1_6;
}

static JNIEnv *acquire_jni_env(JavaVM *jvm, bool *did_attach)
{
	*did_attach = false;
	if (jvm == NULL)
	{
		return NULL;
	}

	JNIEnv *env = NULL;
	jint status = (*jvm)->GetEnv(jvm, (void **)&env, JNI_VERSION_1_6);
	if (status == JNI_OK)
	{
		return env;
	}
	if (status == JNI_EDETACHED)
	{
		if ((*jvm)->AttachCurrentThread(jvm, &env, NULL) == JNI_OK)
		{
			*did_attach = true;
			return env;
		}
	}
	return NULL;
}

static void release_jni_env(JavaVM *jvm, bool did_attach)
{
	if (did_attach && jvm != NULL)
	{
		(*jvm)->DetachCurrentThread(jvm);
	}
}

// Sanitize arbitrary C/FFmpeg bytes into valid ASCII-safe UTF-8 for JNI NewStringUTF
static void sanitize_utf8_for_jni(const char *src, char *dst, size_t dst_size)
{
	if (dst_size == 0) return;
	if (src == NULL)
	{
		dst[0] = '\0';
		return;
	}
	size_t out = 0;
	for (size_t i = 0; src[i] != '\0' && out + 1 < dst_size; i++)
	{
		unsigned char c = (unsigned char)src[i];
		if (c >= 0x20 && c <= 0x7E)
		{
			dst[out++] = (char)c;
		}
		else if (c == '\t')
		{
			dst[out++] = ' ';
		}
		else if (c >= 0x80)
		{
			dst[out++] = '?';
		}
	}
	dst[out] = '\0';
}

static void jni_log_trampoline(int level, const char *message, void *user_data)
{
	jni_callback_ctx_t *ctx = (jni_callback_ctx_t *)user_data;
	if (ctx == NULL || ctx->jvm == NULL || ctx->callback_global == NULL || ctx->on_log_mid == NULL)
	{
		return;
	}

	bool did_attach = false;
	JNIEnv *env = acquire_jni_env(ctx->jvm, &did_attach);
	if (env == NULL)
	{
		return;
	}

	char safe_msg[1024];
	sanitize_utf8_for_jni(message, safe_msg, sizeof(safe_msg));

	jstring jmsg = (*env)->NewStringUTF(env, safe_msg);
	if (jmsg != NULL)
	{
		(*env)->CallVoidMethod(env, ctx->callback_global, ctx->on_log_mid, (jint)level, jmsg);
		if ((*env)->ExceptionCheck(env))
		{
			(*env)->ExceptionClear(env);
		}
		(*env)->DeleteLocalRef(env, jmsg);
	}

	release_jni_env(ctx->jvm, did_attach);
}

static void jni_progress_trampoline(
	int64_t current_frame,
	int64_t total_frames,
	int64_t current_pts_us,
	int64_t total_duration_us,
	int64_t bytes_written,
	float percentage,
	double avg_quant_scale,
	double encoding_speed,
	void *user_data
)
{
	jni_callback_ctx_t *ctx = (jni_callback_ctx_t *)user_data;
	if (ctx == NULL || ctx->jvm == NULL || ctx->callback_global == NULL || ctx->on_progress_mid == NULL)
	{
		return;
	}

	bool did_attach = false;
	JNIEnv *env = acquire_jni_env(ctx->jvm, &did_attach);
	if (env == NULL)
	{
		return;
	}

	(*env)->CallVoidMethod(
		env,
		ctx->callback_global,
		ctx->on_progress_mid,
		(jlong)current_frame,
		(jlong)total_frames,
		(jlong)current_pts_us,
		(jlong)total_duration_us,
		(jlong)bytes_written,
		(jfloat)percentage,
		(jdouble)avg_quant_scale,
		(jdouble)encoding_speed
	);

	if ((*env)->ExceptionCheck(env))
	{
		(*env)->ExceptionClear(env);
	}

	release_jni_env(ctx->jvm, did_attach);
}

static void do_request_cancel(void)
{
	atomic_store(&g_cancel_flag, true);
	__android_log_print(ANDROID_LOG_INFO, JNI_LOG_TAG, "Cancellation requested");
}

static void do_reset_cancel(void)
{
	atomic_store(&g_cancel_flag, false);
}

static jstring do_get_library_info(JNIEnv *env)
{
	char info[320];
#if defined(PSXAVENC_BUILD_HD)
	snprintf(
		info,
		sizeof(info),
		"psxavenc-hd (libpsxavenc_hd.so) [High-Definition MDEC] | FFmpeg %s (avformat %u.%u.%u, avcodec %u.%u.%u)",
		av_version_info(),
		AV_VERSION_MAJOR(avformat_version()),
		AV_VERSION_MINOR(avformat_version()),
		AV_VERSION_MICRO(avformat_version()),
		AV_VERSION_MAJOR(avcodec_version()),
		AV_VERSION_MINOR(avcodec_version()),
		AV_VERSION_MICRO(avcodec_version())
	);
#else
	snprintf(
		info,
		sizeof(info),
		"psxavenc (libpsxavenc.so) [WonderfulToolchain] | FFmpeg %s (avformat %u.%u.%u, avcodec %u.%u.%u)",
		av_version_info(),
		AV_VERSION_MAJOR(avformat_version()),
		AV_VERSION_MINOR(avformat_version()),
		AV_VERSION_MICRO(avformat_version()),
		AV_VERSION_MAJOR(avcodec_version()),
		AV_VERSION_MINOR(avcodec_version()),
		AV_VERSION_MICRO(avcodec_version())
	);
#endif
	return (*env)->NewStringUTF(env, info);
}

static jint do_encode(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jstring j_format_name,
	jboolean j_quiet,
	jint j_file_number,
	jint j_channel_number,
	jint j_cd_speed,
	jint j_channels,
	jint j_frequency,
	jint j_bits_per_sample,
	jint j_interleave,
	jint j_alignment,
	jboolean j_loop,
	jint j_video_width,
	jint j_video_height,
	jint j_video_fps_num,
	jint j_video_fps_den,
	jboolean j_ignore_aspect_ratio,
	jint j_video_quality,
	jint j_video_codec,
	jint j_str_video_id,
	jboolean j_trailing_audio,
	jint j_loop_point_ms,
	jboolean j_disable_loop,
	jboolean j_no_leading_dummy,
	jint j_video_tune,
	jint j_max_threads,
	jstring j_swresample_options,
	jstring j_swscale_options,
	jobject j_callback
)
{
	(void)thiz;

	atomic_store(&g_cancel_flag, false);

	const char *input_path = (j_input_path != NULL) ? (*env)->GetStringUTFChars(env, j_input_path, NULL) : NULL;
	const char *output_path = (j_output_path != NULL) ? (*env)->GetStringUTFChars(env, j_output_path, NULL) : NULL;
	const char *format_name = (j_format_name != NULL) ? (*env)->GetStringUTFChars(env, j_format_name, NULL) : NULL;
	const char *swr_opts = (j_swresample_options != NULL) ? (*env)->GetStringUTFChars(env, j_swresample_options, NULL) : NULL;
	const char *sws_opts = (j_swscale_options != NULL) ? (*env)->GetStringUTFChars(env, j_swscale_options, NULL) : NULL;

	jni_callback_ctx_t cb_ctx;
	memset(&cb_ctx, 0, sizeof(cb_ctx));

	if (g_jvm == NULL)
	{
		(*env)->GetJavaVM(env, &g_jvm);
	}
	cb_ctx.jvm = g_jvm;

	if (j_callback != NULL)
	{
		cb_ctx.callback_global = (*env)->NewGlobalRef(env, j_callback);
		jclass cb_cls = (*env)->GetObjectClass(env, j_callback);
		if (cb_cls != NULL)
		{
			cb_ctx.on_progress_mid = (*env)->GetMethodID(env, cb_cls, "onProgress", "(JJJJJFDD)V");
			cb_ctx.on_log_mid = (*env)->GetMethodID(env, cb_cls, "onLog", "(ILjava/lang/String;)V");
			(*env)->DeleteLocalRef(env, cb_cls);
		}
	}

	psxavenc_android_config_t cfg;
	memset(&cfg, 0, sizeof(cfg));
	cfg.input_path = input_path;
	cfg.output_path = output_path;
	cfg.format_name = format_name;
	cfg.quiet = (j_quiet == JNI_TRUE);
	cfg.file_number = (int)j_file_number;
	cfg.channel_number = (int)j_channel_number;
	cfg.cd_speed = (int)j_cd_speed;
	cfg.channels = (int)j_channels;
	cfg.frequency = (int)j_frequency;
	cfg.bits_per_sample = (int)j_bits_per_sample;
	cfg.interleave = (int)j_interleave;
	cfg.alignment = (int)j_alignment;
	cfg.loop = (j_loop == JNI_TRUE);
	cfg.video_width = (int)j_video_width;
	cfg.video_height = (int)j_video_height;
	cfg.video_fps_num = (int)j_video_fps_num;
	cfg.video_fps_den = (int)j_video_fps_den;
	cfg.ignore_aspect_ratio = (j_ignore_aspect_ratio == JNI_TRUE);
	cfg.video_quality = (int)j_video_quality;
	cfg.video_codec = (int)j_video_codec;
	cfg.str_video_id = (int)j_str_video_id;
	cfg.trailing_audio = (j_trailing_audio == JNI_TRUE);
	cfg.loop_point_ms = (int)j_loop_point_ms;
	cfg.disable_loop = (j_disable_loop == JNI_TRUE);
	cfg.no_leading_dummy = (j_no_leading_dummy == JNI_TRUE);
	cfg.video_tune = (int)j_video_tune;
	cfg.max_threads = (int)j_max_threads;
	cfg.swresample_options = (swr_opts != NULL && swr_opts[0] != '\0') ? swr_opts : NULL;
	cfg.swscale_options = (sws_opts != NULL && sws_opts[0] != '\0') ? sws_opts : NULL;

	char err_buf[512];
	err_buf[0] = '\0';

	int ret = psxavenc_android_run(
		&cfg,
		&g_cancel_flag,
		(cb_ctx.callback_global != NULL) ? jni_log_trampoline : NULL,
		(cb_ctx.callback_global != NULL) ? jni_progress_trampoline : NULL,
		&cb_ctx,
		err_buf,
		sizeof(err_buf)
	);

	if (cb_ctx.callback_global != NULL)
	{
		(*env)->DeleteGlobalRef(env, cb_ctx.callback_global);
		cb_ctx.callback_global = NULL;
	}

	if (input_path != NULL) (*env)->ReleaseStringUTFChars(env, j_input_path, input_path);
	if (output_path != NULL) (*env)->ReleaseStringUTFChars(env, j_output_path, output_path);
	if (format_name != NULL) (*env)->ReleaseStringUTFChars(env, j_format_name, format_name);
	if (swr_opts != NULL) (*env)->ReleaseStringUTFChars(env, j_swresample_options, swr_opts);
	if (sws_opts != NULL) (*env)->ReleaseStringUTFChars(env, j_swscale_options, sws_opts);

	return (jint)ret;
}

static jint do_convert_str_to_avi(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_video_codec_mode,
	jint j_quality,
	jboolean j_include_audio,
	jint j_override_fps,
	jint j_audio_sample_rate,
	jobject j_callback
)
{
	(void)thiz;
	atomic_store(&g_cancel_flag, false);

	const char *input_path = (j_input_path != NULL) ? (*env)->GetStringUTFChars(env, j_input_path, NULL) : NULL;
	const char *output_path = (j_output_path != NULL) ? (*env)->GetStringUTFChars(env, j_output_path, NULL) : NULL;

	jni_callback_ctx_t cb_ctx;
	memset(&cb_ctx, 0, sizeof(cb_ctx));
	if (g_jvm == NULL)
	{
		(*env)->GetJavaVM(env, &g_jvm);
	}
	cb_ctx.jvm = g_jvm;

	if (j_callback != NULL)
	{
		cb_ctx.callback_global = (*env)->NewGlobalRef(env, j_callback);
		jclass cb_cls = (*env)->GetObjectClass(env, j_callback);
		if (cb_cls != NULL)
		{
			cb_ctx.on_progress_mid = (*env)->GetMethodID(env, cb_cls, "onProgress", "(JJJJJFDD)V");
			cb_ctx.on_log_mid = (*env)->GetMethodID(env, cb_cls, "onLog", "(ILjava/lang/String;)V");
			(*env)->DeleteLocalRef(env, cb_cls);
		}
	}

	char err_buf[512];
	err_buf[0] = '\0';

	int ret = psx_convert_str_to_avi(
		input_path,
		output_path,
		(int)j_video_codec_mode,
		(int)j_quality,
		(j_include_audio == JNI_TRUE),
		(int)j_override_fps,
		(int)j_audio_sample_rate,
		&g_cancel_flag,
		(cb_ctx.callback_global != NULL) ? jni_log_trampoline : NULL,
		(cb_ctx.callback_global != NULL) ? jni_progress_trampoline : NULL,
		&cb_ctx,
		err_buf,
		sizeof(err_buf)
	);

	if (cb_ctx.callback_global != NULL)
	{
		(*env)->DeleteGlobalRef(env, cb_ctx.callback_global);
		cb_ctx.callback_global = NULL;
	}
	if (input_path != NULL) (*env)->ReleaseStringUTFChars(env, j_input_path, input_path);
	if (output_path != NULL) (*env)->ReleaseStringUTFChars(env, j_output_path, output_path);

	return (jint)ret;
}

static jint do_convert_xa_to_wav(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_target_file_num,
	jint j_target_channel_num,
	jint j_target_sample_rate,
	jint j_bits_per_sample,
	jobject j_callback
)
{
	(void)thiz;
	atomic_store(&g_cancel_flag, false);

	const char *input_path = (j_input_path != NULL) ? (*env)->GetStringUTFChars(env, j_input_path, NULL) : NULL;
	const char *output_path = (j_output_path != NULL) ? (*env)->GetStringUTFChars(env, j_output_path, NULL) : NULL;

	jni_callback_ctx_t cb_ctx;
	memset(&cb_ctx, 0, sizeof(cb_ctx));
	if (g_jvm == NULL)
	{
		(*env)->GetJavaVM(env, &g_jvm);
	}
	cb_ctx.jvm = g_jvm;

	if (j_callback != NULL)
	{
		cb_ctx.callback_global = (*env)->NewGlobalRef(env, j_callback);
		jclass cb_cls = (*env)->GetObjectClass(env, j_callback);
		if (cb_cls != NULL)
		{
			cb_ctx.on_progress_mid = (*env)->GetMethodID(env, cb_cls, "onProgress", "(JJJJJFDD)V");
			cb_ctx.on_log_mid = (*env)->GetMethodID(env, cb_cls, "onLog", "(ILjava/lang/String;)V");
			(*env)->DeleteLocalRef(env, cb_cls);
		}
	}

	char err_buf[512];
	err_buf[0] = '\0';

	int ret = psx_convert_xa_to_wav(
		input_path,
		output_path,
		(int)j_target_file_num,
		(int)j_target_channel_num,
		(int)j_target_sample_rate,
		(int)j_bits_per_sample,
		&g_cancel_flag,
		(cb_ctx.callback_global != NULL) ? jni_log_trampoline : NULL,
		(cb_ctx.callback_global != NULL) ? jni_progress_trampoline : NULL,
		&cb_ctx,
		err_buf,
		sizeof(err_buf)
	);

	if (cb_ctx.callback_global != NULL)
	{
		(*env)->DeleteGlobalRef(env, cb_ctx.callback_global);
		cb_ctx.callback_global = NULL;
	}
	if (input_path != NULL) (*env)->ReleaseStringUTFChars(env, j_input_path, input_path);
	if (output_path != NULL) (*env)->ReleaseStringUTFChars(env, j_output_path, output_path);

	return (jint)ret;
}

#if defined(PSXAVENC_BUILD_HD)

/* JNI exports for libpsxavenc_hd.so -> PsxAvEncHdBridge */

JNIEXPORT void JNICALL
Java_com_example_nativebridge_PsxAvEncHdBridge_nativeRequestCancel(JNIEnv *env, jobject thiz)
{
	(void)env;
	(void)thiz;
	do_request_cancel();
}

JNIEXPORT void JNICALL
Java_com_example_nativebridge_PsxAvEncHdBridge_nativeResetCancel(JNIEnv *env, jobject thiz)
{
	(void)env;
	(void)thiz;
	do_reset_cancel();
}

JNIEXPORT jstring JNICALL
Java_com_example_nativebridge_PsxAvEncHdBridge_nativeGetLibraryInfo(JNIEnv *env, jobject thiz)
{
	(void)thiz;
	return do_get_library_info(env);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncHdBridge_nativeEncode(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jstring j_format_name,
	jboolean j_quiet,
	jint j_file_number,
	jint j_channel_number,
	jint j_cd_speed,
	jint j_channels,
	jint j_frequency,
	jint j_bits_per_sample,
	jint j_interleave,
	jint j_alignment,
	jboolean j_loop,
	jint j_video_width,
	jint j_video_height,
	jint j_video_fps_num,
	jint j_video_fps_den,
	jboolean j_ignore_aspect_ratio,
	jint j_video_quality,
	jint j_video_codec,
	jint j_str_video_id,
	jboolean j_trailing_audio,
	jint j_loop_point_ms,
	jboolean j_disable_loop,
	jboolean j_no_leading_dummy,
	jint j_video_tune,
	jint j_max_threads,
	jstring j_swresample_options,
	jstring j_swscale_options,
	jobject j_callback
)
{
	return do_encode(
		env, thiz, j_input_path, j_output_path, j_format_name, j_quiet,
		j_file_number, j_channel_number, j_cd_speed, j_channels,
		j_frequency, j_bits_per_sample, j_interleave, j_alignment,
		j_loop, j_video_width, j_video_height, j_video_fps_num,
		j_video_fps_den, j_ignore_aspect_ratio, j_video_quality,
		j_video_codec, j_str_video_id, j_trailing_audio,
		j_loop_point_ms, j_disable_loop, j_no_leading_dummy,
		j_video_tune, j_max_threads,
		j_swresample_options, j_swscale_options, j_callback
	);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncHdBridge_nativeConvertStrToAvi(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_video_codec_mode,
	jint j_quality,
	jboolean j_include_audio,
	jint j_override_fps,
	jint j_audio_sample_rate,
	jobject j_callback
)
{
	return do_convert_str_to_avi(
		env, thiz, j_input_path, j_output_path, j_video_codec_mode,
		j_quality, j_include_audio, j_override_fps, j_audio_sample_rate, j_callback
	);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncHdBridge_nativeConvertXaToWav(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_target_file_num,
	jint j_target_channel_num,
	jint j_target_sample_rate,
	jint j_bits_per_sample,
	jobject j_callback
)
{
	return do_convert_xa_to_wav(
		env, thiz, j_input_path, j_output_path, j_target_file_num,
		j_target_channel_num, j_target_sample_rate, j_bits_per_sample, j_callback
	);
}

#else /* PSXAVENC_BUILD_STANDARD */

/* JNI exports for libpsxavenc.so -> PsxAvEncStandardBridge */

JNIEXPORT void JNICALL
Java_com_example_nativebridge_PsxAvEncStandardBridge_nativeRequestCancel(JNIEnv *env, jobject thiz)
{
	(void)env;
	(void)thiz;
	do_request_cancel();
}

JNIEXPORT void JNICALL
Java_com_example_nativebridge_PsxAvEncStandardBridge_nativeResetCancel(JNIEnv *env, jobject thiz)
{
	(void)env;
	(void)thiz;
	do_reset_cancel();
}

JNIEXPORT jstring JNICALL
Java_com_example_nativebridge_PsxAvEncStandardBridge_nativeGetLibraryInfo(JNIEnv *env, jobject thiz)
{
	(void)thiz;
	return do_get_library_info(env);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncStandardBridge_nativeEncode(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jstring j_format_name,
	jboolean j_quiet,
	jint j_file_number,
	jint j_channel_number,
	jint j_cd_speed,
	jint j_channels,
	jint j_frequency,
	jint j_bits_per_sample,
	jint j_interleave,
	jint j_alignment,
	jboolean j_loop,
	jint j_video_width,
	jint j_video_height,
	jint j_video_fps_num,
	jint j_video_fps_den,
	jboolean j_ignore_aspect_ratio,
	jint j_video_quality,
	jint j_video_codec,
	jint j_str_video_id,
	jboolean j_trailing_audio,
	jint j_loop_point_ms,
	jboolean j_disable_loop,
	jboolean j_no_leading_dummy,
	jint j_video_tune,
	jint j_max_threads,
	jstring j_swresample_options,
	jstring j_swscale_options,
	jobject j_callback
)
{
	return do_encode(
		env, thiz, j_input_path, j_output_path, j_format_name, j_quiet,
		j_file_number, j_channel_number, j_cd_speed, j_channels,
		j_frequency, j_bits_per_sample, j_interleave, j_alignment,
		j_loop, j_video_width, j_video_height, j_video_fps_num,
		j_video_fps_den, j_ignore_aspect_ratio, j_video_quality,
		j_video_codec, j_str_video_id, j_trailing_audio,
		j_loop_point_ms, j_disable_loop, j_no_leading_dummy,
		j_video_tune, j_max_threads,
		j_swresample_options, j_swscale_options, j_callback
	);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncStandardBridge_nativeConvertStrToAvi(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_video_codec_mode,
	jint j_quality,
	jboolean j_include_audio,
	jint j_override_fps,
	jint j_audio_sample_rate,
	jobject j_callback
)
{
	return do_convert_str_to_avi(
		env, thiz, j_input_path, j_output_path, j_video_codec_mode,
		j_quality, j_include_audio, j_override_fps, j_audio_sample_rate, j_callback
	);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncStandardBridge_nativeConvertXaToWav(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_target_file_num,
	jint j_target_channel_num,
	jint j_target_sample_rate,
	jint j_bits_per_sample,
	jobject j_callback
)
{
	return do_convert_xa_to_wav(
		env, thiz, j_input_path, j_output_path, j_target_file_num,
		j_target_channel_num, j_target_sample_rate, j_bits_per_sample, j_callback
	);
}

/* Backwards-compatible PsxAvEncNative direct exports in libpsxavenc.so */

JNIEXPORT void JNICALL
Java_com_example_nativebridge_PsxAvEncNative_nativeRequestCancel(JNIEnv *env, jobject thiz)
{
	(void)env;
	(void)thiz;
	do_request_cancel();
}

JNIEXPORT void JNICALL
Java_com_example_nativebridge_PsxAvEncNative_nativeResetCancel(JNIEnv *env, jobject thiz)
{
	(void)env;
	(void)thiz;
	do_reset_cancel();
}

JNIEXPORT jstring JNICALL
Java_com_example_nativebridge_PsxAvEncNative_nativeGetLibraryInfo(JNIEnv *env, jobject thiz)
{
	(void)thiz;
	return do_get_library_info(env);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncNative_nativeEncode(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jstring j_format_name,
	jboolean j_quiet,
	jint j_file_number,
	jint j_channel_number,
	jint j_cd_speed,
	jint j_channels,
	jint j_frequency,
	jint j_bits_per_sample,
	jint j_interleave,
	jint j_alignment,
	jboolean j_loop,
	jint j_video_width,
	jint j_video_height,
	jint j_video_fps_num,
	jint j_video_fps_den,
	jboolean j_ignore_aspect_ratio,
	jint j_video_quality,
	jint j_video_codec,
	jint j_str_video_id,
	jboolean j_trailing_audio,
	jint j_loop_point_ms,
	jboolean j_disable_loop,
	jboolean j_no_leading_dummy,
	jint j_video_tune,
	jint j_max_threads,
	jstring j_swresample_options,
	jstring j_swscale_options,
	jobject j_callback
)
{
	return do_encode(
		env, thiz, j_input_path, j_output_path, j_format_name, j_quiet,
		j_file_number, j_channel_number, j_cd_speed, j_channels,
		j_frequency, j_bits_per_sample, j_interleave, j_alignment,
		j_loop, j_video_width, j_video_height, j_video_fps_num,
		j_video_fps_den, j_ignore_aspect_ratio, j_video_quality,
		j_video_codec, j_str_video_id, j_trailing_audio,
		j_loop_point_ms, j_disable_loop, j_no_leading_dummy,
		j_video_tune, j_max_threads,
		j_swresample_options, j_swscale_options, j_callback
	);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncNative_nativeConvertStrToAvi(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_video_codec_mode,
	jint j_quality,
	jboolean j_include_audio,
	jint j_override_fps,
	jint j_audio_sample_rate,
	jobject j_callback
)
{
	return do_convert_str_to_avi(
		env, thiz, j_input_path, j_output_path, j_video_codec_mode,
		j_quality, j_include_audio, j_override_fps, j_audio_sample_rate, j_callback
	);
}

JNIEXPORT jint JNICALL
Java_com_example_nativebridge_PsxAvEncNative_nativeConvertXaToWav(
	JNIEnv *env,
	jobject thiz,
	jstring j_input_path,
	jstring j_output_path,
	jint j_target_file_num,
	jint j_target_channel_num,
	jint j_target_sample_rate,
	jint j_bits_per_sample,
	jobject j_callback
)
{
	return do_convert_xa_to_wav(
		env, thiz, j_input_path, j_output_path, j_target_file_num,
		j_target_channel_num, j_target_sample_rate, j_bits_per_sample, j_callback
	);
}

#endif

