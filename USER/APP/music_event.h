#ifndef __MUSIC_EVENT_H__
#define __MUSIC_EVENT_H__

/* 播放/索引事件（AudioTask、StorageTask -> MusicManager 通过 music_evt_queue 上报） */

#include <stdint.h>

#define MUSIC_TITLE_MAX   64

typedef enum
{
    MUSIC_EVT_NONE = 0,
    MUSIC_EVT_TRACK_LOADED,     /* StorageTask: 文件已打开，携带 title / value=duration_ms / aux=file_size */
    MUSIC_EVT_TRACK_STARTED,    /* AudioTask: 首帧解码成功开始播放，value=sample_rate */
    MUSIC_EVT_PROGRESS,         /* AudioTask: value=position_ms，aux=bitrate */
    MUSIC_EVT_TRACK_END,        /* AudioTask: 当前曲目播放结束 */
    MUSIC_EVT_ERROR,            /* value=错误码（负值） */
    MUSIC_EVT_REBUILD_DONE,     /* StorageTask: value=结果（0 成功） */
} music_evt_type_t;

typedef struct
{
    uint8_t type;
    uint8_t reserved[3];
    uint32_t session;
    uint32_t track_id;
    uint32_t value;
    uint32_t aux;
    char title[MUSIC_TITLE_MAX];
} music_event_t;

#endif /* __MUSIC_EVENT_H__ */
