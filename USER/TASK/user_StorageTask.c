#include "user_StorageTask.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"

#include "main.h"
#include "log.h"
#include "fatfs.h"
#include "ff.h"

#include "user_TasksInit.h"
#include "user_UITask.h"
#include "storage_service.h"
#include "audio_service.h"
#include "music_event.h"
#include "music_library.h"
#include "audio_ring_buffer.h"

#define STORAGE_IO_CHUNK   512U

/* ================================================================ 内部状态 */
static FIL s_stream_file;
static bool s_stream_open = false;
static bool s_stream_eof = false;
static uint32_t s_stream_session = 0U;
static uint32_t s_stream_track = 0U;

static bool s_suspended = false;
static volatile bool s_lib_valid = false;
static volatile uint32_t s_lib_songs = 0U;

static uint8_t s_io_buf[STORAGE_IO_CHUNK];
static storage_cmd_t s_cmd;
static storage_resp_t s_resp;
static storage_cmd_t s_api_cmd;
static storage_resp_t s_api_resp;
static FILINFO s_fno;
static music_event_t s_evt;

/* ================================================================ 工具 */
static void post_event(uint8_t type, uint32_t session, uint32_t track_id,
                       uint32_t value, uint32_t aux, const char *title)
{
    if (music_evt_queue == NULL)
    {
        return;
    }
    memset(&s_evt, 0, sizeof(s_evt));
    s_evt.type = type;
    s_evt.session = session;
    s_evt.track_id = track_id;
    s_evt.value = value;
    s_evt.aux = aux;
    if (title != NULL)
    {
        snprintf(s_evt.title, sizeof(s_evt.title), "%s", title);
    }
    if (xQueueSend(music_evt_queue, &s_evt, pdMS_TO_TICKS(5U)) == pdTRUE)
    {
        /* 通知 UI 任务消费音乐事件并刷新（tickless 下不再周期轮询 music_evt_queue） */
        if (UITaskHandle != NULL)
        {
            (void)xTaskNotify(UITaskHandle, UI_NOTIFY_MUSIC_EVT, eSetBits);
        }
    }
}

static void notify_audio(uint32_t mask)
{
    if (AudioTaskHandle != NULL)
    {
        (void)xTaskNotify(AudioTaskHandle, mask, eSetBits);
    }
}

static void send_audio_stop(uint32_t session, uint32_t track_id)
{
    audio_cmd_t ac;

    if (audio_cmd_queue == NULL)
    {
        return;
    }
    memset(&ac, 0, sizeof(ac));
    ac.type = (uint8_t)AUDIO_CMD_STOP;
    ac.session = session;
    ac.track_id = track_id;
    if (xQueueSend(audio_cmd_queue, &ac, pdMS_TO_TICKS(5U)) == pdTRUE)
    {
        notify_audio(AUDIO_NOTIFY_CMD);
    }
}

static void send_resp(void)
{
    if (storage_resp_queue != NULL)
    {
        (void)xQueueSend(storage_resp_queue, &s_resp, pdMS_TO_TICKS(100U));
    }
}

/* ================================================================ 播放流 */
static void stream_close(void)
{
    if (s_stream_open)
    {
        (void)f_close(&s_stream_file);
        s_stream_open = false;
        audio_log_printf("[RING] close\r\n");
    }
    s_stream_eof = true;
    AudioRing_SetEof(true);
}

static void stream_fail(uint32_t session, uint32_t track_id, int code)
{
    stream_close();
    post_event((uint8_t)MUSIC_EVT_ERROR, session, track_id, (uint32_t)code, 0U, NULL);
    send_audio_stop(session, track_id);
}

static void stream_refill(void)
{
    if (!s_stream_open || s_stream_eof)
    {
        return;
    }

    while (!s_stream_eof && AudioRing_Free() >= STORAGE_IO_CHUNK)
    {
        UINT br = 0U;
        FRESULT fr = f_read(&s_stream_file, s_io_buf, STORAGE_IO_CHUNK, &br);

        if (fr != FR_OK)
        {
            audio_log_printf("[STORAGE] stream read failed fr=%d\r\n", (int)fr);
            s_stream_eof = true;
            AudioRing_SetEof(true);
            notify_audio(AUDIO_NOTIFY_RING);
            post_event((uint8_t)MUSIC_EVT_ERROR, s_stream_session, s_stream_track, (uint32_t)(-20), 0U, NULL);
            return;
        }

        if (br > 0U)
        {
            uint32_t off = 0U;
            while (off < (uint32_t)br)
            {
                uint32_t w = AudioRing_Write(&s_io_buf[off], (uint32_t)br - off);
                if (w == 0U)
                {
                    break;
                }
                off += w;
            }
            notify_audio(AUDIO_NOTIFY_RING);
        }

        if (br < STORAGE_IO_CHUNK)
        {
            s_stream_eof = true;
            AudioRing_SetEof(true);
            notify_audio(AUDIO_NOTIFY_RING);
        }
    }
}

static bool is_dot_entry(const char *name)
{
    return (strcmp(name, ".") == 0) || (strcmp(name, "..") == 0);
}

/* ================================================================ 文件浏览 / 删除 */
static void handle_fb_list(void)
{
    DIR dj;
    FRESULT fr;
    uint32_t skip;
    uint32_t skipped = 0U;
    uint8_t count = 0U;
    bool has_more = false;

    memset(&s_resp, 0, sizeof(s_resp));
    s_resp.req = (uint8_t)STORAGE_CMD_FB_LIST;
    s_resp.page = s_cmd.arg32;

    if (s_cmd.path[0] == '\0')
    {
        s_resp.status = -1;
        send_resp();
        return;
    }

    fr = f_opendir(&dj, s_cmd.path);
    if (fr != FR_OK)
    {
        s_resp.status = (fr == FR_NO_PATH || fr == FR_NO_FILE) ? -2 : -1;
        send_resp();
        return;
    }

    skip = s_cmd.arg32 * (uint32_t)FB_PAGE_SIZE;
    while (skipped < skip)
    {
        fr = f_readdir(&dj, &s_fno);
        if (fr != FR_OK || s_fno.fname[0] == '\0')
        {
            break;
        }
        if (is_dot_entry(s_fno.fname))
        {
            continue;
        }
        skipped++;
    }

    while (count < (uint8_t)FB_PAGE_SIZE)
    {
        fr = f_readdir(&dj, &s_fno);
        if (fr != FR_OK || s_fno.fname[0] == '\0')
        {
            break;
        }
        if (is_dot_entry(s_fno.fname))
        {
            continue;
        }
        s_resp.entries[count].is_dir = ((s_fno.fattrib & AM_DIR) != 0U) ? 1U : 0U;
        s_resp.entries[count].size = (uint32_t)s_fno.fsize;
        snprintf(s_resp.entries[count].name, STORAGE_NAME_MAX, "%s", s_fno.fname);
        count++;
    }

    if (count == (uint8_t)FB_PAGE_SIZE)
    {
        /* 探测是否还有下一页 */
        for (;;)
        {
            fr = f_readdir(&dj, &s_fno);
            if (fr != FR_OK || s_fno.fname[0] == '\0')
            {
                break;
            }
            if (is_dot_entry(s_fno.fname))
            {
                continue;
            }
            has_more = true;
            break;
        }
    }

    (void)f_closedir(&dj);
    s_resp.status = 0;
    s_resp.count = (uint32_t)count;
    s_resp.has_more = has_more ? 1U : 0U;
    send_resp();
}

static void handle_fb_delete(void)
{
    FRESULT fr;

    memset(&s_resp, 0, sizeof(s_resp));
    s_resp.req = (uint8_t)STORAGE_CMD_FB_DELETE;

    if (s_cmd.path[0] == '\0')
    {
        s_resp.status = -1;
        send_resp();
        return;
    }

    fr = f_unlink(s_cmd.path);
    if (fr == FR_OK)
    {
        s_resp.status = 0;
        log_printf("[STORAGE] deleted: %s\r\n", s_cmd.path);
    }
    else if (fr == FR_NO_FILE || fr == FR_NO_PATH)
    {
        s_resp.status = -1;
    }
    else if (fr == FR_DENIED)
    {
        s_resp.status = -2;
    }
    else
    {
        s_resp.status = -3;
    }
    send_resp();
}

/* ================================================================ MP3 流打开 */
static void handle_stream_play(void)
{
    char path[STORAGE_PATH_MAX];
    uint32_t file_size = 0U;
    uint16_t folder_id = 0U;
    uint32_t session = s_cmd.session;
    uint32_t track_id = s_cmd.track_id;
    const char *title;
    const char *slash;
    uint8_t id3[10];
    UINT br = 0U;

    stream_close();
    AudioRing_Begin(session);
    audio_log_printf("[RING] begin s=%lu\r\n", (unsigned long)session);
    s_stream_session = session;
    s_stream_track = track_id;

    if (MusicLibrary_GetSongMeta(s_cmd.arg32, &file_size, &folder_id) != 0 ||
        MusicLibrary_GetSongPath(s_cmd.arg32, path, (uint16_t)sizeof(path)) != 0)
    {
        log_printf("[STORAGE] song meta/path failed id=%lu\r\n", (unsigned long)s_cmd.arg32);
        stream_fail(session, track_id, -30);
        return;
    }

    if (f_open(&s_stream_file, path, FA_READ) != FR_OK)
    {
        log_printf("[STORAGE] open failed: %s\r\n", path);
        stream_fail(session, track_id, -31);
        return;
    }

    /* 跳过 ID3v2 标签，减少无效字节与误同步 */
    if (f_read(&s_stream_file, id3, 10U, &br) == FR_OK && br == 10U &&
        id3[0] == 'I' && id3[1] == 'D' && id3[2] == '3')
    {
        uint32_t tag_size = ((uint32_t)(id3[6] & 0x7FU) << 21) |
                            ((uint32_t)(id3[7] & 0x7FU) << 14) |
                            ((uint32_t)(id3[8] & 0x7FU) << 7) |
                            ((uint32_t)(id3[9] & 0x7FU));
        if (tag_size + 10U < file_size)
        {
            (void)f_lseek(&s_stream_file, (FSIZE_t)(tag_size + 10U));
        }
        else
        {
            (void)f_lseek(&s_stream_file, 0);
        }
    }
    else
    {
        (void)f_lseek(&s_stream_file, 0);
    }

    s_stream_eof = false;
    s_stream_open = true;

    slash = strrchr(path, '/');
    title = (slash != NULL) ? (slash + 1) : path;
    post_event((uint8_t)MUSIC_EVT_TRACK_LOADED, session, track_id, file_size, 0U, title);
    audio_log_printf("[STORAGE] stream open id=%lu size=%lu %s\r\n",
                     (unsigned long)s_cmd.arg32, (unsigned long)file_size, path);
}

/* ================================================================ 命令分发 */
static void storage_process_cmd(void)
{
    switch ((storage_cmd_type_t)s_cmd.type)
    {
    case STORAGE_CMD_FB_LIST:
        if (s_suspended)
        {
            memset(&s_resp, 0, sizeof(s_resp));
            s_resp.req = (uint8_t)STORAGE_CMD_FB_LIST;
            s_resp.status = -9;
            send_resp();
        }
        else
        {
            handle_fb_list();
        }
        break;

    case STORAGE_CMD_FB_DELETE:
        if (s_suspended)
        {
            memset(&s_resp, 0, sizeof(s_resp));
            s_resp.req = (uint8_t)STORAGE_CMD_FB_DELETE;
            s_resp.status = -9;
            send_resp();
        }
        else
        {
            handle_fb_delete();
        }
        break;

    case STORAGE_CMD_STREAM_PLAY:
        if (s_suspended)
        {
            send_audio_stop(s_cmd.session, s_cmd.track_id);
            post_event((uint8_t)MUSIC_EVT_ERROR, s_cmd.session, s_cmd.track_id, (uint32_t)(-9), 0U, NULL);
        }
        else
        {
            handle_stream_play();
        }
        break;

    case STORAGE_CMD_STREAM_STOP:
        stream_close();
        break;

    case STORAGE_CMD_REBUILD_DB:
        if (s_suspended)
        {
            post_event((uint8_t)MUSIC_EVT_REBUILD_DONE, 0U, 0U, (uint32_t)(-9), 0U, NULL);
        }
        else
        {
            int rc;
            stream_close();
            log_printf("[STORAGE] rebuild index start\r\n");
            rc = MusicLibrary_Rebuild();
            if (rc == 0)
            {
                const MusicLibraryInfo_t *info = MusicLibrary_GetInfo();
                s_lib_valid = info->valid;
                s_lib_songs = info->song_count;
            }
            post_event((uint8_t)MUSIC_EVT_REBUILD_DONE, 0U, 0U, (uint32_t)rc, 0U, NULL);
        }
        break;

    case STORAGE_CMD_SUSPEND:
        stream_close();
        s_suspended = true;
        memset(&s_resp, 0, sizeof(s_resp));
        s_resp.req = (uint8_t)STORAGE_CMD_SUSPEND;
        s_resp.status = 0;
        send_resp();
        log_printf("[STORAGE] suspended for usb mode\r\n");
        break;

    case STORAGE_CMD_RESUME:
        s_suspended = false;
        {
            int rc = MusicLibrary_LoadInfo();
            if (rc == 0)
            {
                const MusicLibraryInfo_t *info = MusicLibrary_GetInfo();
                s_lib_valid = info->valid;
                s_lib_songs = info->song_count;
            }
            else
            {
                s_lib_valid = false;
                s_lib_songs = 0U;
            }
        }
        log_printf("[STORAGE] resumed\r\n");
        break;

    default:
        break;
    }
}

/* ================================================================ 对外查询/挂起接口 */
bool StorageTask_IsLibraryValid(void)
{
    return s_lib_valid;
}

uint32_t StorageTask_GetLibrarySongCount(void)
{
    return s_lib_songs;
}

uint32_t StorageTask_GetRebuildScanned(void)
{
    return MusicLibrary_GetInfo()->rebuild_scanned;
}

int StorageTask_SuspendForUsb(uint32_t timeout_ms)
{
    TickType_t total;
    TickType_t start;

    if (storage_cmd_queue == NULL || storage_resp_queue == NULL)
    {
        return -1;
    }

    memset(&s_api_cmd, 0, sizeof(s_api_cmd));
    s_api_cmd.type = (uint8_t)STORAGE_CMD_SUSPEND;
    if (xQueueSend(storage_cmd_queue, &s_api_cmd, pdMS_TO_TICKS(200U)) != pdTRUE)
    {
        return -2;
    }
    if (StorageTaskHandle != NULL)
    {
        (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_CMD, eSetBits);
    }

    total = pdMS_TO_TICKS(timeout_ms);
    start = xTaskGetTickCount();
    for (;;)
    {
        TickType_t elapsed = xTaskGetTickCount() - start;
        TickType_t remain;

        if (elapsed >= total)
        {
            return -3;
        }
        remain = total - elapsed;
        if (xQueueReceive(storage_resp_queue, &s_api_resp, remain) != pdTRUE)
        {
            return -4;
        }
        if (s_api_resp.req == (uint8_t)STORAGE_CMD_SUSPEND)
        {
            return (s_api_resp.status == 0) ? 0 : -5;
        }
        /* 丢弃其它类型的过期响应，继续等待 */
    }
}

void StorageTask_ResumeFromUsb(void)
{
    if (storage_cmd_queue == NULL)
    {
        return;
    }
    memset(&s_api_cmd, 0, sizeof(s_api_cmd));
    s_api_cmd.type = (uint8_t)STORAGE_CMD_RESUME;
    if (xQueueSend(storage_cmd_queue, &s_api_cmd, pdMS_TO_TICKS(100U)) == pdTRUE &&
        StorageTaskHandle != NULL)
    {
        (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_CMD, eSetBits);
    }
}

/* ================================================================ 任务入口 */
void StorageTask(void *argument)
{
    int rc;

    (void)argument;

    User_Tasks_WaitForHardwareReady();

    MusicLibrary_Init();
    rc = MusicLibrary_LoadInfo();
    if (rc == 0)
    {
        const MusicLibraryInfo_t *info = MusicLibrary_GetInfo();
        s_lib_valid = info->valid;
        s_lib_songs = info->song_count;
        log_printf("[STORAGE] task start, index ok songs=%lu folders=%lu gen=%lu\r\n",
                   (unsigned long)info->song_count,
                   (unsigned long)info->folder_count,
                   (unsigned long)info->generation);
    }
    else
    {
        s_lib_valid = false;
        s_lib_songs = 0U;
        log_printf("[STORAGE] task start, index missing/corrupt rc=%d\r\n", rc);
    }

    for (;;)
    {
        uint32_t bits = 0U;

        /* 优先级 1：流打开且环形缓冲有空位时连续读文件填充（每次填满为止） */
        if (s_stream_open && !s_stream_eof && !s_suspended &&
            AudioRing_Free() >= STORAGE_IO_CHUNK)
        {
            stream_refill();
        }

        /* 优先级 2：处理队列里的全部待执行命令（Sender 已置 CMD 通知位） */
        if (xQueueReceive(storage_cmd_queue, &s_cmd, 0U) == pdTRUE)
        {
            storage_process_cmd();
            continue;
        }

        /* 若填充后仍有空位（例如被中断后恢复），立即继续填，不进入等待 */
        if (s_stream_open && !s_stream_eof && !s_suspended &&
            AudioRing_Free() >= STORAGE_IO_CHUNK)
        {
            continue;
        }

        /* 阻塞等待通知：CMD（新命令）或 RING（AudioTask 消费环形缓冲后腾出空间）。
         * 流 EOF/未打开/已挂起时只等 CMD；无超时轮询。 */
        (void)xTaskNotifyWait(0U, 0xFFFFFFFFUL, &bits, portMAX_DELAY);
    }
}
