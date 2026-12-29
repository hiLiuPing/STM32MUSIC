#ifndef __AUDIO_EQ_APP_H__
#define __AUDIO_EQ_APP_H__

/*
 * 10 段图形均衡器（仅作用于内部 MP3 软解 PCM；蓝牙通道硬件直通 DAC 不经过 MCU）。
 *
 * 处理位置：AudioTask 解码后的 PCM（16bit 立体声交错）→ EQ → 音量/响度增益 → I2S2。
 * 滤波器：每段一个 RBJ peaking biquad（Q=1.414，约 1 倍频程），10 段级联；
 *         中心频率 31/62/125/250/500/1k/2k/4k/8k/16k Hz，增益 -6~+6dB，步进 1dB。
 * 线程模型：UI 只改预设/自定义增益并递增版本号（无阻塞）；AudioTask 在音频块开头
 *           发现版本变化才重算系数并清滤波器状态，处理路径不做动态分配。
 */

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_EQ_BANDS       10U
#define AUDIO_EQ_GAIN_MIN    (-6)
#define AUDIO_EQ_GAIN_MAX    (6)

typedef enum
{
    AUDIO_EQ_OFF = 0,
    AUDIO_EQ_ROCK,
    AUDIO_EQ_POP,
    AUDIO_EQ_JAZZ,
    AUDIO_EQ_CLASSICAL,
    AUDIO_EQ_ELECTRONIC,
    AUDIO_EQ_HIPHOP,
    AUDIO_EQ_VOCAL,
    AUDIO_EQ_METAL,
    AUDIO_EQ_CUSTOM,
    AUDIO_EQ_PRESET_COUNT
} audio_eq_preset_t;

void AudioEQ_Init(void);

/* 预设 / 自定义增益（UI 或初始化上下文调用，立即返回） */
void    AudioEQ_SetPreset(uint8_t preset);
uint8_t AudioEQ_GetPreset(void);
void    AudioEQ_SetCustomGain(uint8_t band, int8_t db);
int8_t  AudioEQ_GetCustomGain(uint8_t band);

/* 采样率变化（由 AudioTask 在解码得知采样率后调用） */
void AudioEQ_SetSampleRate(uint32_t sample_rate_hz);

/* 清滤波器历史状态（由 AudioTask 在切歌/停止时调用） */
void AudioEQ_Reset(void);

/* 处理一段 16bit 立体声交错 PCM（原地修改；仅 AudioTask 调用） */
void AudioEQ_Process(int16_t *interleaved, uint32_t frames);

/* 预设名 / 频段标签（UI 显示用；英文源串，由翻译层翻译） */
const char *AudioEQ_PresetName(uint8_t preset);
const char *AudioEQ_BandLabel(uint8_t band);

#ifdef __cplusplus
}
#endif

#endif /* __AUDIO_EQ_APP_H__ */
