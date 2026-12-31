#ifndef __MUSIC_MANAGER_H__
#define __MUSIC_MANAGER_H__

/*
 * MusicManager（APP 层，无独立任务）：播放队列 / 播放状态快照 / 播放模式 / 会话管理。
 *
 * 架构关系（参考 STM32F407_MP3_音乐库与任务架构设计要求.md）：
 *   UI 页面 / 设置 -> MusicManager（普通函数调用）
 *   MusicManager -> StorageTask（storage_cmd_queue）与 AudioTask（audio_cmd_queue）
 *   StorageTask / AudioTask -> MusicManager（music_evt_queue，在 MusicMgr_Tick 中统一消费）
 *   UI 通过 MusicMgr_GetState() 读取状态快照，不直接访问任务内部数据。
 *
 * 会话隔离：每次切歌递增 session_id，事件携带 session_id/track_id，过期事件被丢弃。
 */

#include <stdint.h>
#include <stdbool.h>

#define MUSIC_MAX_TRACKS   512U
#define MUSIC_TITLE_LEN    64

typedef enum
{
    PLAY_SOURCE_ALL = 0,
    PLAY_SOURCE_FOLDER,
    PLAY_SOURCE_CUSTOM,
} PlaySourceType_t;

typedef enum
{
    PLAY_MODE_ORDER = 0,      /* 顺序播放，播完停止 */
    PLAY_MODE_REPEAT_ONE,     /* 单曲循环 */
    PLAY_MODE_REPEAT_ALL,     /* 列表循环 */
    PLAY_MODE_SHUFFLE,        /* 随机播放（Shuffle Bag） */
    PLAY_MODE_COUNT
} PlayMode_t;

typedef struct
{
    char title[MUSIC_TITLE_LEN];
    uint32_t duration_ms;
    uint32_t position_ms;
    uint32_t file_size;         /* 当前曲目文件字节数（估时兜底用） */
    uint32_t current_index;
    uint32_t playlist_count;
    uint32_t song_id;
    uint32_t session_id;
    uint32_t track_id;
    uint32_t sample_rate;
    bool playing;
    bool paused;
    bool buffering;
    bool error;
    uint8_t play_mode;
    uint8_t volume;
} MusicState_t;

/* 跨任务媒体控制命令（AppDataTask 手势判定 -> UITask，按当前音源分发到蓝牙/MP3）。 */
typedef enum
{
    MEDIA_CTRL_VOL_UP = 0,
    MEDIA_CTRL_VOL_DOWN,
    MEDIA_CTRL_PREV,
    MEDIA_CTRL_NEXT,
} MediaCtrlCmd_t;

void MusicMgr_Init(void);
void MusicMgr_Tick(void);                 /* 由 UITask 每帧调用：消费事件队列、更新状态机 */

void MusicMgr_PlayAll(void);
void MusicMgr_Toggle(void);               /* 播放/暂停/继续 */
void MusicMgr_Pause(void);
void MusicMgr_Resume(void);
void MusicMgr_Next(void);
void MusicMgr_Prev(void);
void MusicMgr_Stop(void);

void MusicMgr_SetMode(uint8_t mode);
uint8_t MusicMgr_GetMode(void);
void MusicMgr_SetVolume(uint8_t volume);
uint8_t MusicMgr_GetVolume(void);

void MusicMgr_GetState(MusicState_t *out);

/* 音乐索引重建 */
int MusicMgr_RebuildLibrary(void);
bool MusicMgr_IsRebuilding(void);
uint32_t MusicMgr_GetRebuildScanned(void);
/* 取出并清除“重建刚完成”的通知：返回 1 表示有新结果，*result 为 0 成功 / 负值失败 */
int MusicMgr_PollRebuildDone(int *result);

/* 供 UI 查询（实际由 StorageTask 维护索引状态） */
bool MusicMgr_IsLibraryValid(void);
uint32_t MusicMgr_GetLibrarySongCount(void);

#endif /* __MUSIC_MANAGER_H__ */
