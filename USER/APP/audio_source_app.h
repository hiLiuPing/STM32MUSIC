#ifndef __AUDIO_SOURCE_APP_H__
#define __AUDIO_SOURCE_APP_H__

/*
 * 音源切换服务（APP 层）。
 *
 *   AUDIO_SRC_MP3 (0)：内部 MP3 软解（I2S2 DMA -> DAC），默认。
 *   AUDIO_SRC_BT  (1)：外部蓝牙输入（蓝牙模块 -> DAC 模拟通道），
 *                      同时停止内部软解播放并启动 I2S3 接收用于频谱显示。
 *
 * 切换动作：
 *   - 切到蓝牙：停止 MusicManager 播放队列（AudioTask 停 I2S2/解码/读流），
 *     DAC_App_SetSource(true) 打开蓝牙模块（SYS_CTRL=1）、选择蓝牙通道
 *     （DAC_CHOOSE=1）、解除耳放静音（HPEN=1），并启动 I2S3 蓝牙频谱采集。
 *   - 切回 MP3：停止 I2S3 频谱采集，DAC_App_SetSource(false) 关蓝牙、
 *     选回 MP3 通道并静音耳放，等待用户重新播放。
 *
 * 仅可在 UI 任务上下文调用（内部会向 AudioTask/StorageTask 投递停止命令）。
 */

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    AUDIO_SRC_MP3 = 0,      /* 内部 MP3 软解（默认） */
    AUDIO_SRC_BT  = 1,      /* 外部蓝牙输入           */
} audio_source_t;

/* 设置音源；返回 0 成功（source 非法值按 MP3 处理）。 */
int AudioSource_Set(uint8_t source);
uint8_t AudioSource_Get(void);
bool AudioSource_IsBt(void);

#ifdef __cplusplus
}
#endif

#endif /* __AUDIO_SOURCE_APP_H__ */
