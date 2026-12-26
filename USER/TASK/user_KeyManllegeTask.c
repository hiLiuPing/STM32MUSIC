/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_KeyManllegeTask.h"
#include "main.h"
#include "key.h"
#include "led_app.h"
#include "log.h"
#include "FreeRTOS.h"
#include "queue.h"

/*
 * 输入分发任务（参考 music_blu_ai / user_KeyManllegeTask.c）。
 *
 * KeyTask 只负责采样并把 key_event_t 写入 Key_Power_queue；
 * 本任务从队列取出事件，统一翻译成 LED 灯效等业务动作。
 * 当前只启用 key / led / log，因此先用单击循环切换灯效验证整条链路，
 * 后续移植音乐与 UI 模块时，在这里按 key_event.type / id 补充分发分支。
 */

/* 单击时循环切换的灯效列表（bring-up 验证用）。 */
static const LED_EVT_t s_led_cycle[] = {
    LED_EVT_STATIC_RED,
    LED_EVT_STATIC_GREEN,
    LED_EVT_STATIC_BLUE,
    LED_EVT_BREATH_GREEN,
    LED_EVT_RAINBOW,
};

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
    }
}
