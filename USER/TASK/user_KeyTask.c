/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_KeyTask.h"
#include "main.h"
#include "key.h"
#include "log.h"
#include "FreeRTOS.h"
#include "queue.h"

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
 * 按键采样任务（参考 music_blu_ai/user_KeyTask.c）。
 * 只负责扫描实体按键并把原始事件写入 Key_Power_queue；
 * 事件到 LED / 音乐 / UI 的分发由 KeyManllegeTask 完成。
 */
void KeyTask(void *argument)
{
    (void)argument;

    key_event_t key_event;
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
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(10U));
    }
}
