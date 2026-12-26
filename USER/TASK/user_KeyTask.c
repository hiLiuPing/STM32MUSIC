/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_KeyTask.h"
#include "main.h"
#include "key.h"
#include "led_app.h"
#include "log.h"
#include "FreeRTOS.h"
#include "queue.h"

/* 按键单击时供 bring-up 验证使用的灯效循环（后续由按键管理任务接管）。 */
static const LED_EVT_t s_led_cycle[] = {
    LED_EVT_STATIC_RED,
    LED_EVT_STATIC_GREEN,
    LED_EVT_STATIC_BLUE,
    LED_EVT_BREATH_GREEN,
    LED_EVT_RAINBOW,
};

static void KeyTask_SendPowerEvent(const key_event_t *evt)
{
    static uint32_t s_power_drop_count = 0U;

    if (Key_Power_queue == NULL || evt == NULL)
    {
        return;
    }

    if (xQueueSend(Key_Power_queue, evt, 0) != pdPASS)
    {
        s_power_drop_count++;
        if ((s_power_drop_count & 0x07UL) == 0UL)
        {
            log_printf("[KeyPowerQ] dropped=%lu\r\n", (unsigned long)s_power_drop_count);
        }
    }
}

/*
 * 按键采样任务。
 * 每 10ms 扫描一次实体按键，产生事件后：
 *   - 投递到 Key_Power_queue（供后续业务任务处理）；
 *   - 单击时向 LED_cmd_queue 投递下一组灯效命令（bring-up 阶段验证用）。
 */
void KeyTask(void *argument)
{
    (void)argument;

    key_event_t key_event;
    uint32_t led_index = 0U;
    TickType_t last_wake;

    User_Tasks_WaitForHardwareReady();

    last_wake = xTaskGetTickCount();
    for (;;)
    {
        if (Key_Scan(&key_event))
        {
            log_printf("[KEY] id=%u evt=%u\r\n",
                       (unsigned)key_event.id,
                       (unsigned)key_event.type);

            KeyTask_SendPowerEvent(&key_event);

            if (key_event.type == KEY_EVT_CLICK)
            {
                if (xQueueSend(LED_cmd_queue, &s_led_cycle[led_index], 0) == pdPASS)
                {
                    led_index = (led_index + 1U) % (sizeof(s_led_cycle) / sizeof(s_led_cycle[0]));
                }
            }
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(10U));
    }
}
