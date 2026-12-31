#ifndef __MUSIC_FFT_APP_H__
#define __MUSIC_FFT_APP_H__

/*
 * 音乐频谱 FFT 服务（APP 层）。
 *
 * 数据来源有两个：
 *   1) 内部 MP3 软解：AudioTask 把解码后的 16bit 立体声 PCM 喂给
 *      MusicFFT_Mp3FeedS16()（取左声道做频谱），停止/暂停时调 MusicFFT_Mp3Stop()；
 *   2) 蓝牙播放：I2S3 从机接收（DMA 循环），由 MusicFFTTask 处理 DMA 半区，
 *      通过 MusicFFT_BtStart()/MusicFFT_BtStop() 进入/退出蓝牙频谱采集。
 *
 * 处理流程参考 music_blu_ai：抽取到约 12kHz 的显示采样率 -> 256 点 Hann 窗
 * 实数 FFT（CMSIS-DSP）-> 32 个线性均匀频段（bin 1..127，约 47Hz~6kHz）
 * 能量 -> 自动峰值归一化 + 平滑衰减。
 */

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MUSIC_FFT_SIZE            256U
#define MUSIC_FFT_BAR_COUNT       32U     /* 与参考工程 32 列频谱一致（Music 页 32 条柱） */
#define MUSIC_FFT_BAR_MAX         32U     /* 柱高量化等级 0..32 */
#define MUSIC_FFT_VIS_RATE_HZ     12000U  /* 抽取后的可视化采样率（bin 宽约 47Hz） */
#define MUSIC_FFT_BT_DEFAULT_RATE 48000U

/* MusicFFTTask 任务通知位（I2S3 DMA 回调 -> MusicFFTTask） */
#define MUSIC_FFT_NOTIFY_HALF     (1UL << 0)
#define MUSIC_FFT_NOTIFY_FULL     (1UL << 1)
#define MUSIC_FFT_NOTIFY_ERROR    (1UL << 2)

typedef enum
{
    MUSIC_FFT_SRC_NONE = 0,
    MUSIC_FFT_SRC_MP3,
    MUSIC_FFT_SRC_BT,
} music_fft_source_t;

void MusicFFT_Init(void);
bool MusicFFT_IsReady(void);

/* 数据源切换 ---------------------------------------------------------- */
/* MP3 解码 PCM：stereo 为 16bit 立体声交织（L,R,L,R...），frames 为每声道采样数。
 * 首次调用（或采样率变化）会自动启动 MP3 源并清空历史频谱。 */
void MusicFFT_Mp3FeedS16(const int16_t *stereo, uint32_t frames, uint32_t sample_rate_hz);
void MusicFFT_Mp3Stop(void);

/* 蓝牙 I2S3 DMA 接收：启动后由 MusicFFTTask 消费半区数据 */
int  MusicFFT_BtStart(uint32_t sample_rate_hz);
void MusicFFT_BtStop(void);
void MusicFFT_BtProcessHalf(uint8_t half_index);
void MusicFFT_BtHandleError(void);

/* 界面活动开关：息屏时置 false，暂停 MP3 FFT 计算与蓝牙 I2S3 DMA 接收；
 * 亮屏恢复后自动重启当前数据源。默认 true（保持上电行为）。 */
void MusicFFT_SetUiActive(bool active);
bool MusicFFT_IsUiActive(void);

/* 查询/复位 ----------------------------------------------------------- */
bool MusicFFT_IsActive(void);
void MusicFFT_Reset(void);       /* 清空频谱累积与柱高，不切换数据源 */
void MusicFFT_GetBars(uint8_t out[MUSIC_FFT_BAR_COUNT]);

#ifdef __cplusplus
}
#endif

#endif /* __MUSIC_FFT_APP_H__ */
