#ifndef __MP3_PROBE_APP_H__
#define __MP3_PROBE_APP_H__

/*
 * MP3 时长探测（APP 层）：在 StorageTask 中打开播放流文件后调用。
 * 通过扫描首个 MPEG 帧头解析码率/采样率，优先读取 Xing/Info/VBRI 头中的帧数，
 * 否则按 (文件剩余字节 * 8 / 码率) 估算时长；同时返回首个音频帧的偏移。
 */

#include <stdint.h>
#include "ff.h"

/* 分析 FIL 当前指向的 MP3 流：
 *   file_size   : 文件总字节数
 *   start_offset: 已跳过 ID3v2 后的起始偏移
 *   *duration_ms: 输出总时长（毫秒），失败为 0
 *   *data_offset: 输出首个 MPEG 帧起始偏移（失败时为 start_offset）
 * 成功时文件指针定位到 *data_offset，返回 0；失败返回负值（文件指针回到 start_offset）。 */
int Mp3Probe_Analyze(FIL *f, uint32_t file_size, uint32_t start_offset,
                     uint32_t *duration_ms, uint32_t *data_offset);

#endif /* __MP3_PROBE_APP_H__ */
