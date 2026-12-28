#ifndef __LYRIC_APP_H__
#define __LYRIC_APP_H__

/*
 * LRC 歌词服务（APP 层）：
 *   - LyricApp_Load 仅在 StorageTask 上下文调用（内部使用 FatFs）；
 *   - 解析同目录同名 .lrc/.LRC 文件为按时间排序的歌词行表（静态存储，禁止 malloc）；
 *   - LyricApp_Find 按播放位置查找当前行，供 StorageTask 在进度同步时推送事件；
 *   - 支持 UTF-8（含 BOM）、[offset:xx] 标签、一行多时间标签、带时间戳空行。
 */

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define LYRIC_LINE_BYTES   96U     /* 单行歌词 UTF-8 缓冲（含结尾 0） */
#define LYRIC_EVT_TEXT     96U

typedef enum
{
    LYRIC_EVT_NONE = 0,
    LYRIC_EVT_CLEAR,       /* 清空显示（切歌/停止/无歌词） */
    LYRIC_EVT_LINE,        /* 当前歌词行，text 可为空串（前奏/间奏） */
} lyric_evt_type_t;

/* StorageTask 投递给 UI（lyric_evt_queue）的歌词事件 */
typedef struct
{
    uint8_t  type;         /* lyric_evt_type_t */
    uint8_t  reserved[3];
    uint32_t session;
    uint32_t time_ms;      /* 触发事件时的播放位置 */
    char     text[LYRIC_EVT_TEXT];
} lyric_evt_t;

void    LyricApp_Init(void);
void    LyricApp_Reset(void);

/* 在 StorageTask 中调用：为音频文件加载同名 LRC。
 * 返回 1 成功（已解析出至少一行），0 无歌词/无有效行，<0 文件打开失败。 */
int     LyricApp_Load(const char *audio_path, uint32_t session);

/* 是否有已加载的歌词 */
bool    LyricApp_HasLyric(void);

/* 按播放位置查找当前行；返回是否切换到新行（changed=1），out 写入当前行文本（可空串）。 */
int     LyricApp_Find(uint32_t position_ms, char *out, int out_n, int *changed);

/* OEM/GBK -> UTF-8（FatFs 文件名显示用，纯函数，任意任务可调用）：
 * 已是合法 UTF-8 则原样拷贝；否则按 GBK 转码。按完整字符截断并 NUL 结尾，返回写入字节数。 */
size_t  LyricApp_Utf8FromOem(const char *src, char *dst, size_t dst_n);

#endif /* __LYRIC_APP_H__ */
