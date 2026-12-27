#ifndef __AUDIO_SERVICE_H__
#define __AUDIO_SERVICE_H__

/*
 * MusicManager -> AudioTask 控制命令队列接口。
 * 队列句柄：audio_cmd_queue（在 user_TasksInit.c 创建）。
 */

#include <stdint.h>

typedef enum
{
    AUDIO_CMD_NONE = 0,
    AUDIO_CMD_START,         /* 开始/切换播放：session/track_id 标识本次会话 */
    AUDIO_CMD_STOP,          /* 停止播放并停止 I2S DMA */
    AUDIO_CMD_PAUSE,         /* 暂停输出（保留当前位置） */
    AUDIO_CMD_RESUME,        /* 恢复输出 */
    AUDIO_CMD_SET_VOLUME,    /* arg32 = 0..100 */
} audio_cmd_type_t;

typedef struct
{
    uint8_t type;
    uint8_t reserved[3];
    uint32_t arg32;
    uint32_t session;
    uint32_t track_id;
} audio_cmd_t;

/* AudioTask 任务通知位（xTaskNotify eSetBits） */
#define AUDIO_NOTIFY_RING      (1UL << 0)   /* StorageTask: 环形缓冲有新数据/EOF */
#define AUDIO_NOTIFY_HALF0     (1UL << 1)   /* DMA ISR: 半区 0 播放完毕可填充 */
#define AUDIO_NOTIFY_HALF1     (1UL << 2)   /* DMA ISR: 半区 1 播放完毕可填充 */
#define AUDIO_NOTIFY_CMD       (1UL << 3)   /* 命令发送方: audio_cmd_queue 有新命令 */

#endif /* __AUDIO_SERVICE_H__ */
