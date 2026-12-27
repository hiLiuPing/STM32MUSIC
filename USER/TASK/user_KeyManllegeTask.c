/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_KeyManllegeTask.h"
#include "user_UITask.h"
#include "main.h"
#include "key.h"
#include "led_app.h"
#include "log.h"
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
        (key_event->type != KEY_EVT_REPEAT))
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

        case KEY_EVT_DOWN:
        case KEY_EVT_UP:
        case KEY_EVT_REPEAT:
        default:
            break;
        }

        /* 转发给 UI 任务：由当前页面/弹窗决定是否消费。 */
        KeyManager_SendToUI(&key_event);
    }
}
