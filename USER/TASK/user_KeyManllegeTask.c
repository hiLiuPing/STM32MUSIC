/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_KeyManllegeTask.h"
#include "user_UITask.h"
#include "main.h"
#include "key.h"
#include "led_app.h"
#include "log.h"
#include "audio_source_app.h"
#include "music_app.h"
#include "lumen_port.h"
#include "FreeRTOS.h"
#include "queue.h"

/*
 * 输入分发任务（参考 STM32L471_FAN_V2/user_KeyManllegeTask.c）。
 *
 * KeyTask 只负责采样并把 key_event_t 写入 Key_Power_queue；
 * 本任务从队列取出事件，统一分发：
 *   1. LED 业务事件（LED_cmd_queue）
 *   2. UI 按键事件（ui_key_queue）-> UITask 读取后映射为 LUMEN 事件，
 *      由 LUMEN 分发给当前页面/弹窗消费（等价于参考工程的
 *      KeyManllegeTask -> EGUI_Key_queue -> EGUIHandlerTask -> 当前页面 key_consume）。
 */

/* 单击时循环切换的灯效列表（bring-up 验证用）。 */
static const LED_EVT_t s_led_cycle[] = {
    LED_EVT_STATIC_RED,
    LED_EVT_STATIC_GREEN,
    LED_EVT_STATIC_BLUE,
    LED_EVT_BREATH_GREEN,
    LED_EVT_RAINBOW,
};

/* 只把 LUMEN 需要的离散事件转发给 UI（DOWN/UP 由 Key_Scan 上报给内部处理即可）。 */
static void KeyManager_SendToUI(const key_event_t *key_event)
{
    static uint32_t s_ui_key_drop_count = 0U;
    key_event_t stale;

    if ((ui_key_queue == NULL) || (key_event == NULL))
    {
        return;
    }

    if ((key_event->type != KEY_EVT_CLICK) &&
        (key_event->type != KEY_EVT_LONG) &&
        (key_event->type != KEY_EVT_REPEAT) &&
        (key_event->type != KEY_EVT_UP))
    {
        return;
    }
    /* 仅返回键需要把松开事件送给 UI（长按关机确认中途松手取消） */
    if ((key_event->type == KEY_EVT_UP) && (key_event->id != KEY_ID_B))
    {
        return;
    }

    if (xQueueSend(ui_key_queue, key_event, 0U) == pdPASS)
    {
        if (UITaskHandle != NULL)
        {
            (void)xTaskNotify(UITaskHandle, UI_NOTIFY_KEY, eSetBits);
        }
        return;
    }

    /* UI 队列满：丢弃最旧的一条，确保最新按键动作能送达当前页面。 */
    (void)xQueueReceive(ui_key_queue, &stale, 0U);
    if (xQueueSend(ui_key_queue, key_event, 0U) == pdPASS)
    {
        if (UITaskHandle != NULL)
        {
            (void)xTaskNotify(UITaskHandle, UI_NOTIFY_KEY, eSetBits);
        }
    }
    else
    {
        s_ui_key_drop_count++;
        if ((s_ui_key_drop_count & 0x07U) == 0U)
        {
            log_printf("[UIKeyQ] dropped=%lu\r\n", (unsigned long)s_ui_key_drop_count);
        }
    }
}

static void KeyMgr_SendLedEvent(LED_EVT_t evt)
{
    LED_EVT_t stale_evt;

    if (LED_cmd_queue == NULL)
    {
        return;
    }

    if (xQueueSend(LED_cmd_queue, &evt, 0) == pdPASS)
    {
        return;
    }

    /* 队列满时丢弃一条旧命令后重发，保证最新灯效命令不被阻塞。 */
    (void)xQueueReceive(LED_cmd_queue, &stale_evt, 0);
    if (xQueueSend(LED_cmd_queue, &evt, 0) != pdPASS)
    {
        log_printf("[LEDQ] drop evt=%d\r\n", (int)evt);
    }
}

/*
 * 蓝牙音源且当前停在 Music 页面（设置面板未打开）时的按键分发：
 *   短按 OK    -> 播放/暂停（CMD_PLAY_STOP）
 *   短按 LEFT  -> 上一曲（CMD_PREV）
 *   短按 RIGHT -> 下一曲（CMD_NEXT）
 *   长按 LEFT  -> 音量-（CMD_VOL_DOWN）
 *   长按 RIGHT -> 音量+（CMD_VOL_UP）
 * 长按 OK 仍交给 UI 打开 Music 设置面板（切换音源/MP3 音量等）。
 * 返回 true 表示事件已由蓝牙音乐控制消费，不再转发给 UI。
 */
static bool KeyMgr_HandleBtMusicKey(const key_event_t *evt)
{
    if ((evt == NULL) || !AudioSource_IsBt() || !Lumen_IsMusicControlActive())
    {
        return false;
    }

    switch (evt->id)
    {
    case KEY_ID_OK:
        if (evt->type == KEY_EVT_CLICK)
        {
            music_send_cmd(CMD_PLAY_STOP);
            log_printf("[KEYMGR] BT play/pause\r\n");
            return true;
        }
        /* 长按 OK 产生的连发事件丢弃；LONG 本身不接管，继续转发给 UI 打开设置面板 */
        return (evt->type == KEY_EVT_REPEAT);

    case KEY_ID_LEFT:
        if (evt->type == KEY_EVT_CLICK)
        {
            music_send_cmd(CMD_PREV);
            log_printf("[KEYMGR] BT prev\r\n");
            return true;
        }
        if (evt->type == KEY_EVT_LONG)
        {
            music_send_cmd(CMD_VOL_DOWN);
            log_printf("[KEYMGR] BT vol-\r\n");
            return true;
        }
        return (evt->type == KEY_EVT_REPEAT);

    case KEY_ID_RIGHT:
        if (evt->type == KEY_EVT_CLICK)
        {
            music_send_cmd(CMD_NEXT);
            log_printf("[KEYMGR] BT next\r\n");
            return true;
        }
        if (evt->type == KEY_EVT_LONG)
        {
            music_send_cmd(CMD_VOL_UP);
            log_printf("[KEYMGR] BT vol+\r\n");
            return true;
        }
        return (evt->type == KEY_EVT_REPEAT);

    default:
        return false;
    }
}

void KeyManllegeTask(void *argument)
{
    (void)argument;

    key_event_t key_event;
    uint32_t led_index = 0U;

    User_Tasks_WaitForHardwareReady();

    for (;;)
    {
        if (xQueueReceive(Key_Power_queue, &key_event, portMAX_DELAY) != pdPASS)
        {
            continue;
        }

        /* 任意按键操作（含息屏唤醒键）都刷新定时关机倒计时 */
        Lumen_TimerOff_Activity();

        /* 息屏/变暗/亮屏过渡期间：任意按键先用于点亮屏幕，本次事件只送 UI
         * 由 LUMEN 消费为唤醒，不触发蓝牙音乐控制或 LED 等业务分发。 */
        if (!Lumen_IsDisplayAwake())
        {
            KeyManager_SendToUI(&key_event);
            continue;
        }

        /* 蓝牙音源 + Music 页：按键转换为蓝牙控制命令（经 music_cmd_queue 由 MusicTask 执行） */
        if (KeyMgr_HandleBtMusicKey(&key_event))
        {
            continue;
        }

        switch (key_event.type)
        {
        case KEY_EVT_CLICK:
            /* bring-up：单击按键循环切换 LED 灯效。 */
            KeyMgr_SendLedEvent(s_led_cycle[led_index]);
            log_printf("[KEYMGR] id=%u click -> led evt=%u\r\n",
                       (unsigned)key_event.id,
                       (unsigned)s_led_cycle[led_index]);
            led_index = (led_index + 1U) % (sizeof(s_led_cycle) / sizeof(s_led_cycle[0]));
            break;

        case KEY_EVT_LONG:
            /* TODO: 长按业务（音乐停止/关机确认等）后续移植。 */
            log_printf("[KEYMGR] id=%u long\r\n", (unsigned)key_event.id);
            break;

        case KEY_EVT_UP:
            /* 松开事件由 UI 消费（关机确认取消），LED 侧无需处理 */
            break;

        case KEY_EVT_DOWN:
        case KEY_EVT_REPEAT:
        default:
            break;
        }

        /* 转发给 UI 任务：由当前页面/弹窗决定是否消费。 */
        KeyManager_SendToUI(&key_event);
    }
}
