/*
 * awc-audio.h —— 进程回环音频采集（WASAPI Process Loopback）
 *
 * 原生窗口采集的音频走 wasapi_process_output_capture，而它内部用
 * ms_find_window() 定位窗口，同样过 check_window_valid()，
 * 对 WS_EX_TOOLWINDOW 窗口必然抛 "Failed to find window"。
 *
 * 因此这里不复用原生音频源，改为直接按 PID 做进程回环：
 *   ActivateAudioInterfaceAsync + AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK
 * 语义与原生一致（采集目标窗口所属进程及其子进程树），只是绕开了窗口枚举。
 *
 * 许可证：GPL-2.0-or-later
 */

#pragma once

#include <obs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct awc_audio awc_audio_t;

/*
 * 启动对 pid 的进程回环采集，音频直接输出到 owner 源。
 * 立即返回（真正的激活在内部线程完成），失败通过日志与 awc_audio_error() 反映。
 */
awc_audio_t *awc_audio_start(obs_source_t *owner, unsigned long pid);

/* 停止并释放；可传 NULL */
void awc_audio_stop(awc_audio_t *a);

/* 当前目标 PID；0 表示未启动 */
unsigned long awc_audio_pid(awc_audio_t *a);

/* 会话是否已真正建立（激活成功且处于运行态） */
bool awc_audio_running(awc_audio_t *a);

/* 最近一次采集到的峰值（0.0~1.0），无数据时返回 0 */
float awc_audio_peak(awc_audio_t *a);

#ifdef __cplusplus
}
#endif
