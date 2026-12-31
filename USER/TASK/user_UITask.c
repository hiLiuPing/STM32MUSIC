#include "user_UITask.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#include "key.h"
#include "log.h"
#include "lumen_port.h"
#include "user_TasksInit.h"
#include "apps.h"
#include "audio_source_app.h"
#include "music_app.h"
#include "music_manager.h"
#include "sys_state_app.h"

#define UI_INIT_RETRY_MS     1000U
#define UI_WAIT_FOREVER      0xFFFFFFFFUL
/* 陀螺仪音量手势步进：与 Music 页/设置面板的 2% 步进保持一致 */
#define UI_GYRO_VOLUME_STEP  2

/* 执行 AppDataTask 经 media_cmd_queue 投递的手势媒体控制命令：
 * 蓝牙音源 -> music_send_cmd()（模拟蓝牙模块按键，由 MusicTask 执行）；
 * 内部 MP3 -> MusicMgr 播放控制（仅在 UI 任务单线程调用）。 */
static void UITask_ApplyMediaCmd(MediaCtrlCmd_t cmd)
{
    bool bt = AudioSource_IsBt();
    uint32_t hint = 0U;

    switch (cmd)
    {
    case MEDIA_CTRL_VOL_UP:
        hint = SYS_STATE_EVT_HINT_VOL_UP;
        if (bt)
        {
            music_send_cmd(CMD_VOL_UP);
        }
        else
        {
            lm_ui_t *ui = Lumen_GetUi();
            if (ui != NULL)
            {
                int32_t v = lm_setting(ui, S_VOLUME) + UI_GYRO_VOLUME_STEP;
                if (v > 100)
                {
                    v = 100;
                }
                v &= ~1;
                lm_setting_set(ui, S_VOLUME, v);
            }
        }
        break;

    case MEDIA_CTRL_VOL_DOWN:
        hint = SYS_STATE_EVT_HINT_VOL_DOWN;
        if (bt)
        {
            music_send_cmd(CMD_VOL_DOWN);
        }
        else
        {
            lm_ui_t *ui = Lumen_GetUi();
            if (ui != NULL)
            {
                int32_t v = lm_setting(ui, S_VOLUME) - UI_GYRO_VOLUME_STEP;
                if (v < 0)
                {
                    v = 0;
                }
                v &= ~1;
                lm_setting_set(ui, S_VOLUME, v);
            }
        }
        break;

    case MEDIA_CTRL_PREV:
        hint = SYS_STATE_EVT_HINT_PREV;
        if (bt)
        {
            music_send_cmd(CMD_PREV);
        }
        else
        {
            MusicMgr_Prev();
        }
        break;

    case MEDIA_CTRL_NEXT:
        hint = SYS_STATE_EVT_HINT_NEXT;
        if (bt)
        {
            music_send_cmd(CMD_NEXT);
        }
        else
        {
            MusicMgr_Next();
        }
        break;

    default:
        break;
    }

    if (hint != 0U)
    {
        Lumen_PostSystemHint(hint);
    }
}

/*
 * UI 任务（参考 music_blu_ai 的 OLEDTask：有事件才动作，无事件即阻塞休眠）。
 *
 * 唤醒来源：
 *   - KeyManllegeTask -> ui_key_queue + UI_NOTIFY_KEY
 *   - AudioTask/StorageTask -> music_evt_queue + UI_NOTIFY_MUSIC_EVT
 *   - Lumen_PortNextWakeMs() 决定的动画帧(10ms) / 静止亮屏(1s) / 息屏(无限等待)
 */
void UITask(void *argument)
{
    key_event_t key_event;
    uint32_t notify_bits;

    (void)argument;

    User_Tasks_WaitForHardwareReady();

    while (Lumen_PortInit() != 0)
    {
        log_printf("[UI] lumen port init failed, retry\r\n");
        vTaskDelay(pdMS_TO_TICKS(UI_INIT_RETRY_MS));
    }

    for (;;)
    {
        uint32_t wait_ms;
        TickType_t wait_ticks;
        MediaCtrlCmd_t media_cmd;

        /* 消费本周期内所有按键事件（事件已在队列中，Lumen_HandleKeyEvent 只入 LUMEN 队列）。 */
        while (xQueueReceive(ui_key_queue, &key_event, 0U) == pdPASS)
        {
            Lumen_HandleKeyEvent(&key_event);
        }

        /* 消费陀螺仪手势媒体控制命令（仅亮屏且音乐播放中才会由 AppDataTask 投递）。 */
        while (xQueueReceive(media_cmd_queue, &media_cmd, 0U) == pdPASS)
        {
            UITask_ApplyMediaCmd(media_cmd);
        }

        /* 推进一帧：内部消费 music_evt_queue（MusicMgr_Tick）、更新动画并刷屏。 */
        Lumen_Tick();

        wait_ms = Lumen_PortNextWakeMs();
        if (wait_ms >= UI_WAIT_FOREVER)
        {
            wait_ticks = portMAX_DELAY;
        }
        else
        {
            wait_ticks = pdMS_TO_TICKS(wait_ms);
        }

        notify_bits = 0U;
        (void)xTaskNotifyWait(0U, 0xFFFFFFFFUL, &notify_bits, wait_ticks);
    }
}
