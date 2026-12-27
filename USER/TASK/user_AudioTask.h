#ifndef __USER_AUDIO_TASK_H__
#define __USER_AUDIO_TASK_H__

/*
 * AudioTask：MP3 解码与 I2S DMA 播放任务（优先级 tskIDLE_PRIORITY + 5）。
 * 数据通路：MP3 压缩环形缓冲 -> Helix 解码 -> PCM 双半缓冲 -> I2S2 DMA -> ES9018K2M。
 * 约束：不直接访问 FatFs；只消费 audio_cmd_queue 与环形缓冲，事件通过 music_evt_queue 上报。
 */

void AudioTask(void *argument);

#endif /* __USER_AUDIO_TASK_H__ */
