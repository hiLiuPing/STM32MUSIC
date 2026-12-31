#include "music_manager.h"

#include <stdio.h>
#include <string.h>

#include "FreeRTOS.h"
#include "task.h"

#include "log.h"
#include "user_TasksInit.h"
#include "user_StorageTask.h"
#include "storage_service.h"
#include "audio_service.h"
#include "music_event.h"

/* ================================================================ 内部状态 */
static MusicState_t s_state;
static PlaySourceType_t s_source = PLAY_SOURCE_ALL;
static PlayMode_t s_mode = PLAY_MODE_ORDER;
static uint8_t s_volume = 20U;
static uint32_t s_session = 0U;
static uint32_t s_queue_index = 0U;
static uint16_t s_shuffle_bag[MUSIC_MAX_TRACKS];
static bool s_shuffle_ready = false;
static uint32_t s_rng = 0x12345678UL;

static bool s_rebuilding = false;
static bool s_rebuild_done_flag = false;
static int s_rebuild_result = 0;

/* UI 任务单线程调用，静态收发缓冲节省栈空间 */
static storage_cmd_t s_scmd;
static audio_cmd_t s_acmd;

/* ================================================================ 工具 */
static uint32_t next_rand(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static uint32_t queue_total(void)
{
    uint32_t n;

    if (!StorageTask_IsLibraryValid())
    {
        return 0U;
    }
    n = StorageTask_GetLibrarySongCount();
    if (n > MUSIC_MAX_TRACKS)
    {
        n = MUSIC_MAX_TRACKS;
    }
    return n;
}

static void shuffle_build(uint32_t keep_index, uint32_t keep_song)
{
    uint32_t n = queue_total();
    uint32_t i;
    uint32_t j;
    uint16_t tmp;

    if (n > MUSIC_MAX_TRACKS)
    {
        n = MUSIC_MAX_TRACKS;
    }
    for (i = 0U; i < n; i++)
    {
        s_shuffle_bag[i] = (uint16_t)i;
    }
    for (i = n; i > 1U; i--)
    {
        j = next_rand() % i;
        tmp = s_shuffle_bag[i - 1U];
        s_shuffle_bag[i - 1U] = s_shuffle_bag[j];
        s_shuffle_bag[j] = tmp;
    }
    s_shuffle_ready = true;

    /* 让当前曲目保持在当前队列下标，避免切换随机模式时跳歌 */
    if (keep_index < n)
    {
        for (i = 0U; i < n; i++)
        {
            if (s_shuffle_bag[i] == (uint16_t)keep_song)
            {
                tmp = s_shuffle_bag[keep_index];
                s_shuffle_bag[keep_index] = s_shuffle_bag[i];
                s_shuffle_bag[i] = tmp;
                break;
            }
        }
    }
}

static uint32_t queue_song_at(uint32_t index, uint32_t total)
{
    if (index >= total)
    {
        return 0U;
    }
    if (s_mode == PLAY_MODE_SHUFFLE)
    {
        if (!s_shuffle_ready)
        {
            shuffle_build(index, index);
        }
        return (uint32_t)s_shuffle_bag[index];
    }
    return index;
}

static void send_storage_cmd(uint8_t type, uint32_t arg32, uint32_t session, uint32_t track_id)
{
    if (storage_cmd_queue == NULL)
    {
        return;
    }
    memset(&s_scmd, 0, sizeof(s_scmd));
    s_scmd.type = type;
    s_scmd.arg32 = arg32;
    s_scmd.session = session;
    s_scmd.track_id = track_id;
    if (xQueueSend(storage_cmd_queue, &s_scmd, pdMS_TO_TICKS(100U)) == pdTRUE &&
        StorageTaskHandle != NULL)
    {
        (void)xTaskNotify(StorageTaskHandle, STORAGE_NOTIFY_CMD, eSetBits);
    }
}

static void send_audio_cmd(uint8_t type, uint32_t arg32, uint32_t session, uint32_t track_id)
{
    if (audio_cmd_queue == NULL)
    {
        return;
    }
    memset(&s_acmd, 0, sizeof(s_acmd));
    s_acmd.type = type;
    s_acmd.arg32 = arg32;
    s_acmd.session = session;
    s_acmd.track_id = track_id;
    if (xQueueSend(audio_cmd_queue, &s_acmd, pdMS_TO_TICKS(100U)) == pdTRUE &&
        AudioTaskHandle != NULL)
    {
        (void)xTaskNotify(AudioTaskHandle, AUDIO_NOTIFY_CMD, eSetBits);
    }
}

static void start_track(uint32_t index)
{
    uint32_t total;
    uint32_t song_id;

    if (s_rebuilding)
    {
        return;
    }
    total = queue_total();
    if (total == 0U)
    {
        s_state.playing = false;
        s_state.paused = false;
        s_state.buffering = false;
        s_state.error = true;
        return;
    }
    if (index >= total)
    {
        index = 0U;
    }

    if (s_mode == PLAY_MODE_SHUFFLE && !s_shuffle_ready)
    {
        shuffle_build(index, index);
    }
    song_id = queue_song_at(index, total);

    s_session++;
    if (s_session == 0U)
    {
        s_session = 1U;
    }
    s_queue_index = index;

    taskENTER_CRITICAL();
    s_state.session_id = s_session;
    s_state.track_id = s_session;
    s_state.song_id = song_id;
    s_state.current_index = index;
    s_state.playlist_count = total;
    s_state.playing = true;
    s_state.paused = false;
    s_state.buffering = true;
    s_state.error = false;
    s_state.position_ms = 0U;
    s_state.duration_ms = 0U;
    s_state.file_size = 0U;
    s_state.sample_rate = 0U;
    snprintf(s_state.title, sizeof(s_state.title), "Loading...");
    taskEXIT_CRITICAL();

    audio_log_printf("[MUSIC] start idx=%lu/%lu song=%lu s=%lu mode=%u\r\n",
               (unsigned long)index, (unsigned long)total,
               (unsigned long)song_id, (unsigned long)s_session,
               (unsigned)s_mode);
    send_storage_cmd((uint8_t)STORAGE_CMD_STREAM_PLAY, song_id, s_session, s_session);
    send_audio_cmd((uint8_t)AUDIO_CMD_START, 0U, s_session, s_session);
}

/* ================================================================ 事件处理 */
static void handle_event(const music_event_t *evt)
{
    switch ((music_evt_type_t)evt->type)
    {
    case MUSIC_EVT_TRACK_LOADED:
        taskENTER_CRITICAL();
        if (evt->session != s_state.session_id)
        {
            taskEXIT_CRITICAL();
            break;
        }
        if (evt->title[0] != '\0')
        {
            snprintf(s_state.title, sizeof(s_state.title), "%s", evt->title);
        }
        /* value = 总时长（ms，StorageTask 探测得到），aux = 文件大小（字节） */
        s_state.duration_ms = evt->value;
        s_state.file_size = evt->aux;
        s_state.position_ms = 0U;
        taskEXIT_CRITICAL();
        break;

    case MUSIC_EVT_TRACK_STARTED:
        taskENTER_CRITICAL();
        if (evt->session == s_state.session_id)
        {
            s_state.buffering = false;
            s_state.playing = true;
            s_state.error = false;
            s_state.sample_rate = evt->value;
        }
        taskEXIT_CRITICAL();
        break;

    case MUSIC_EVT_PROGRESS:
        taskENTER_CRITICAL();
        if (evt->session != s_state.session_id || evt->track_id != s_state.track_id)
        {
            taskEXIT_CRITICAL();
            break;
        }
        s_state.position_ms = evt->value;
        /* 兜底：探测失败（duration=0）时用 文件大小*8/码率 估算总时长；
         * 若已有明显不合理的时长（小于当前位置），也在此校正 */
        if ((evt->aux != 0U) && (s_state.file_size != 0U) &&
            ((s_state.duration_ms == 0U) || (s_state.duration_ms < evt->value)))
        {
            uint64_t est = ((uint64_t)s_state.file_size * 8000ULL) / (uint64_t)evt->aux;
            if ((est > 0ULL) && (est < 0xFFFFFFFFULL))
            {
                s_state.duration_ms = (uint32_t)est;
            }
        }
        taskEXIT_CRITICAL();
        break;

    case MUSIC_EVT_TRACK_END:
        {
            uint32_t total;
            uint32_t next = 0U;
            int action = 0;     /* 0 无动作，1 重播当前，2 切到 next */

            taskENTER_CRITICAL();
            if ((evt->session != s_state.session_id) || (evt->track_id != s_state.track_id) ||
                (!s_state.playing))
            {
                taskEXIT_CRITICAL();
                break;
            }
            total = queue_total();
            if (total == 0U)
            {
                s_state.playing = false;
                taskEXIT_CRITICAL();
                break;
            }
            if (s_mode == PLAY_MODE_REPEAT_ONE)
            {
                action = 1;
                next = s_queue_index;
            }
            else
            {
                next = s_queue_index + 1U;
                if (next >= total)
                {
                    if (s_mode == PLAY_MODE_ORDER)
                    {
                        s_state.playing = false;
                        s_state.paused = false;
                        s_state.buffering = false;
                        s_state.position_ms = s_state.duration_ms;
                        action = 0;
                    }
                    else
                    {
                        next = 0U;
                        if (s_mode == PLAY_MODE_SHUFFLE)
                        {
                            /* 一轮播完重新洗牌（不保留旧首曲，避免每轮都以同一首开头） */
                            shuffle_build(0xFFFFFFFFU, 0U);
                        }
                        action = 2;
                    }
                }
                else
                {
                    action = 2;
                }
            }
            taskEXIT_CRITICAL();

            if (action == 1)
            {
                start_track(next);
            }
            else if (action == 2)
            {
                audio_log_printf("[MUSIC] end idx=%lu mode=%u -> next=%lu\r\n",
                           (unsigned long)s_queue_index, (unsigned)s_mode, (unsigned long)next);
                start_track(next);
            }
        }
        break;

    case MUSIC_EVT_ERROR:
        taskENTER_CRITICAL();
        if (evt->session == 0U || evt->session == s_state.session_id)
        {
            s_state.error = true;
            s_state.buffering = false;
            s_state.playing = false;
            s_state.paused = false;
        }
        taskEXIT_CRITICAL();
        break;

    case MUSIC_EVT_REBUILD_DONE:
        s_rebuilding = false;
        s_rebuild_result = (int)evt->value;
        s_rebuild_done_flag = true;
        break;

    default:
        break;
    }
}

/* ================================================================ 初始化 / Tick */
void MusicMgr_Init(void)
{
    memset(&s_state, 0, sizeof(s_state));
    s_source = PLAY_SOURCE_ALL;
    s_mode = PLAY_MODE_ORDER;
    s_volume = 20U;
    s_session = 0U;
    s_queue_index = 0U;
    s_shuffle_ready = false;
    s_rebuilding = false;
    s_rebuild_done_flag = false;
    s_rebuild_result = 0;
    s_state.play_mode = (uint8_t)s_mode;
    s_state.volume = s_volume;
    s_rng = (uint32_t)xTaskGetTickCount() | 0x1UL;
}

void MusicMgr_Tick(void)
{
    music_event_t evt;

    if (music_evt_queue == NULL)
    {
        return;
    }
    while (xQueueReceive(music_evt_queue, &evt, 0U) == pdTRUE)
    {
        handle_event(&evt);
    }
}

/* ================================================================ 播放控制 */
void MusicMgr_PlayAll(void)
{
    uint32_t total = queue_total();

    if (total == 0U)
    {
        s_state.error = true;
        s_state.playing = false;
        return;
    }
    s_source = PLAY_SOURCE_ALL;
    if (s_mode == PLAY_MODE_SHUFFLE)
    {
        shuffle_build(0U, 0U);
    }
    start_track(0U);
}

void MusicMgr_Toggle(void)
{
    bool playing;
    bool paused;

    taskENTER_CRITICAL();
    playing = s_state.playing;
    paused = s_state.paused;
    taskEXIT_CRITICAL();
    if (playing)
    {
        if (paused)
        {
            MusicMgr_Resume();
        }
        else
        {
            MusicMgr_Pause();
        }
    }
    else
    {
        if (queue_total() > 0U)
        {
            start_track((s_queue_index < queue_total()) ? s_queue_index : 0U);
        }
        else
        {
            MusicMgr_PlayAll();
        }
    }
}

void MusicMgr_Pause(void)
{
    bool do_pause = false;

    taskENTER_CRITICAL();
    if (s_state.playing && !s_state.paused)
    {
        s_state.paused = true;
        do_pause = true;
    }
    taskEXIT_CRITICAL();
    if (do_pause)
    {
        audio_log_printf("[MUSIC] pause s=%lu\r\n", (unsigned long)s_state.session_id);
        send_audio_cmd((uint8_t)AUDIO_CMD_PAUSE, 0U, s_state.session_id, s_state.track_id);
    }
}

void MusicMgr_Resume(void)
{
    bool do_resume = false;

    taskENTER_CRITICAL();
    if (s_state.playing && s_state.paused)
    {
        s_state.paused = false;
        do_resume = true;
    }
    taskEXIT_CRITICAL();
    if (do_resume)
    {
        audio_log_printf("[MUSIC] resume s=%lu\r\n", (unsigned long)s_state.session_id);
        send_audio_cmd((uint8_t)AUDIO_CMD_RESUME, 0U, s_state.session_id, s_state.track_id);
    }
}

void MusicMgr_Next(void)
{
    uint32_t total = queue_total();
    uint32_t next;

    if (total == 0U || s_rebuilding)
    {
        audio_log_printf("[MUSIC] next ignored total=%lu reb=%u\r\n",
                   (unsigned long)total, s_rebuilding ? 1U : 0U);
        return;
    }
    if (!s_state.playing)
    {
        start_track(0U);
        return;
    }
    if (s_mode == PLAY_MODE_SHUFFLE)
    {
        next = s_queue_index + 1U;
        if (next >= total)
        {
            shuffle_build(0xFFFFFFFFU, 0U);
            next = 0U;
        }
    }
    else
    {
        next = s_queue_index + 1U;
        if (next >= total)
        {
            next = 0U;
        }
    }
    audio_log_printf("[MUSIC] next %lu->%lu\r\n",
               (unsigned long)s_queue_index, (unsigned long)next);
    start_track(next);
}

void MusicMgr_Prev(void)
{
    uint32_t total = queue_total();
    uint32_t prev;

    if (total == 0U || s_rebuilding)
    {
        audio_log_printf("[MUSIC] prev ignored total=%lu reb=%u\r\n",
                   (unsigned long)total, s_rebuilding ? 1U : 0U);
        return;
    }
    if (!s_state.playing)
    {
        start_track(0U);
        return;
    }
    if (s_queue_index == 0U)
    {
        prev = total - 1U;
    }
    else
    {
        prev = s_queue_index - 1U;
    }
    audio_log_printf("[MUSIC] prev %lu->%lu\r\n",
               (unsigned long)s_queue_index, (unsigned long)prev);
    start_track(prev);
}

void MusicMgr_Stop(void)
{
    /* 使旧会话事件失效 */
    s_session++;
    if (s_session == 0U)
    {
        s_session = 1U;
    }
    taskENTER_CRITICAL();
    s_state.session_id = s_session;
    s_state.track_id = s_session;
    s_state.playing = false;
    s_state.paused = false;
    s_state.buffering = false;
    s_state.position_ms = 0U;
    taskEXIT_CRITICAL();

    audio_log_printf("[MUSIC] stop s=%lu\r\n", (unsigned long)s_session);
    send_audio_cmd((uint8_t)AUDIO_CMD_STOP, 0U, s_session, s_session);
    send_storage_cmd((uint8_t)STORAGE_CMD_STREAM_STOP, 0U, s_session, s_session);
}

void MusicMgr_SetMode(uint8_t mode)
{
    if (mode >= (uint8_t)PLAY_MODE_COUNT)
    {
        mode = 0U;
    }
    s_mode = (PlayMode_t)mode;
    taskENTER_CRITICAL();
    s_state.play_mode = mode;
    taskEXIT_CRITICAL();
    if (s_mode == PLAY_MODE_SHUFFLE)
    {
        uint32_t total = queue_total();
        uint32_t keep_song = (s_state.playing && total > 0U) ? s_state.song_id : 0U;
        uint32_t keep_index = s_queue_index;
        shuffle_build(keep_index, keep_song);
    }
}

uint8_t MusicMgr_GetMode(void)
{
    return (uint8_t)s_mode;
}

void MusicMgr_SetVolume(uint8_t volume)
{
    if (volume > 100U)
    {
        volume = 100U;
    }
    audio_log_printf("[MUSIC] setvol %u->%u\r\n", (unsigned)s_volume, (unsigned)volume);
    s_volume = volume;
    taskENTER_CRITICAL();
    s_state.volume = volume;
    taskEXIT_CRITICAL();
    send_audio_cmd((uint8_t)AUDIO_CMD_SET_VOLUME, volume, s_state.session_id, s_state.track_id);
}

uint8_t MusicMgr_GetVolume(void)
{
    return s_volume;
}

void MusicMgr_GetState(MusicState_t *out)
{
    if (out == NULL)
    {
        return;
    }
    taskENTER_CRITICAL();
    *out = s_state;
    taskEXIT_CRITICAL();
    if (out->playlist_count == 0U)
    {
        uint32_t n = queue_total();
        if (n > 0U)
        {
            out->playlist_count = n;
        }
    }
}

/* ================================================================ 索引重建 */
int MusicMgr_RebuildLibrary(void)
{
    if (s_rebuilding)
    {
        return -1;
    }
    if (s_state.playing)
    {
        MusicMgr_Stop();
        vTaskDelay(pdMS_TO_TICKS(30U));     /* 给 StorageTask 处理停止命令的时间 */
    }
    s_rebuilding = true;
    s_rebuild_done_flag = false;
    s_rebuild_result = 0;
    send_storage_cmd((uint8_t)STORAGE_CMD_REBUILD_DB, 0U, 0U, 0U);
    return 0;
}

bool MusicMgr_IsRebuilding(void)
{
    return s_rebuilding;
}

uint32_t MusicMgr_GetRebuildScanned(void)
{
    return StorageTask_GetRebuildScanned();
}

int MusicMgr_PollRebuildDone(int *result)
{
    if (!s_rebuild_done_flag)
    {
        return 0;
    }
    s_rebuild_done_flag = false;
    if (result != NULL)
    {
        *result = s_rebuild_result;
    }
    return 1;
}

bool MusicMgr_IsLibraryValid(void)
{
    return StorageTask_IsLibraryValid();
}

uint32_t MusicMgr_GetLibrarySongCount(void)
{
    return StorageTask_GetLibrarySongCount();
}
