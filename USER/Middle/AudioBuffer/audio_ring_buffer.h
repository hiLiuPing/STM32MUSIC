#ifndef __AUDIO_RING_BUFFER_H__
#define __AUDIO_RING_BUFFER_H__

/*
 * MP3 压缩数据环形缓冲（StorageTask 生产 -> AudioTask 消费）。
 *  - 单写单读：StorageTask 调 Write，AudioTask 调 Read；
 *  - session 标记当前流会话，切换歌曲时 Begin() 清空并切会话，避免旧数据串歌；
 *  - eof 标记文件读取结束，AudioTask 消费完剩余数据后判定曲目结束；
 *  - 所有操作在任务上下文调用（内部用短临界区保护索引）。
 */

#include <stdint.h>
#include <stdbool.h>

/* 12KB：128kbps 约 0.75s、320kbps 约 0.30s 缓冲（原 6KB 在 SD 并发读字形/
 * 文件浏览时余量不足，容易 underrun）。位于 CCMRAM，不占 SRAM1。 */
#define AUDIO_RING_SIZE   12288U

void AudioRing_Init(void);

/* 开始/重置一个播放会话：清空数据、eof=false、记录 session */
void AudioRing_Begin(uint32_t session);
uint32_t AudioRing_Session(void);

void AudioRing_Clear(void);

void AudioRing_SetEof(bool eof);
bool AudioRing_IsEof(void);

uint32_t AudioRing_Used(void);
uint32_t AudioRing_Free(void);

/* 写入最多 len 字节，返回实际写入字节数（<= len，<= Free） */
uint32_t AudioRing_Write(const uint8_t *src, uint32_t len);

/* 读取最多 max_len 字节，返回实际读取字节数（<= max_len，<= Used） */
uint32_t AudioRing_Read(uint8_t *dst, uint32_t max_len);

#endif /* __AUDIO_RING_BUFFER_H__ */
