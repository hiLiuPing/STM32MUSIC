#ifndef __USER_MUSICFFTTASK_H__
#define __USER_MUSICFFTTASK_H__

/*
 * MusicFFTTask（优先级 tskIDLE_PRIORITY + 3）：
 * 接收 I2S3 RX DMA 半区/全区中断通知，在任务上下文处理蓝牙音频频谱数据，
 * 同时实现 I2S3 RX BSP 的中断钩子。MP3 软解频谱直接在 AudioTask 中喂入。
 */

void MusicFFTTask(void *argument);

#endif /* __USER_MUSICFFTTASK_H__ */
