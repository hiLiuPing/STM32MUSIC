#ifndef __STORAGE_SERVICE_H__
#define __STORAGE_SERVICE_H__

/*
 * Storage 服务接口（APP 层契约）：StorageTask 独占 FatFs，其它模块通过消息队列访问。
 *  - GUI/FileBrowser -> storage_cmd_queue（FB_LIST / FB_DELETE 等，同步等待 storage_resp_queue）
 *  - MusicManager    -> storage_cmd_queue（STREAM_PLAY / STREAM_STOP / REBUILD_DB，结果走 music_evt_queue）
 * 队列句柄集中定义在 USER/TASK/user_TasksInit.c。
 */

#include <stdint.h>
#include <stdbool.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#define STORAGE_PATH_MAX      256
#define STORAGE_NAME_MAX      64
#define FB_PAGE_SIZE          8

typedef enum
{
    STORAGE_CMD_FB_LIST = 1,      /* 分页列目录（同步响应） */
    STORAGE_CMD_FB_DELETE,        /* 删除文件/空目录（同步响应） */
    STORAGE_CMD_STREAM_PLAY,      /* 打开歌曲并填充 MP3 环形缓冲（结果走事件） */
    STORAGE_CMD_STREAM_STOP,      /* 停止当前流、关闭文件、清空环形缓冲 */
    STORAGE_CMD_REBUILD_DB,       /* 重建音乐索引（结果走事件） */
    STORAGE_CMD_SUSPEND,          /* 进入 U 盘模式前挂起（同步响应） */
    STORAGE_CMD_RESUME,           /* 退出 U 盘模式后恢复 */
} storage_cmd_type_t;

typedef struct
{
    uint8_t is_dir;
    uint8_t reserved[3];
    uint32_t size;
    char name[STORAGE_NAME_MAX];
} fb_entry_t;

typedef struct
{
    uint8_t type;                 /* storage_cmd_type_t */
    uint8_t reserved;
    uint16_t reserved2;
    uint32_t arg32;               /* page index / song_id */
    uint32_t session;             /* 播放会话号 */
    uint32_t track_id;
    uint32_t seq;                 /* 同步请求序号：响应原样带回，用于丢弃迟到/错配响应 */
    char path[STORAGE_PATH_MAX];  /* FB_LIST path / FB_DELETE path */
} storage_cmd_t;

typedef struct
{
    uint8_t req;                  /* 对应请求类型 */
    int8_t status;                /* 0 成功，负值失败 */
    uint8_t has_more;             /* FB_LIST: 是否还有下一页 */
    uint8_t reserved;
    uint32_t page;
    uint32_t count;
    uint32_t seq;                 /* 对应请求的 seq */
    fb_entry_t entries[FB_PAGE_SIZE];
} storage_resp_t;

#endif /* __STORAGE_SERVICE_H__ */
