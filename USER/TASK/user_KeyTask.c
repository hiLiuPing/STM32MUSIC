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
    uint32_t bits;

    User_Tasks_WaitForHardwareReady();

    for (;;)
    {
        /* 以任务通知方式等待：可由 KeyTask_Notify 立即唤醒，或 10ms 扫描节拍超时。
         * 注意：硬件上 PA0(SW) 与 PC0(KEY_LEFT) 共用 EXTI0 线，无法同时做边沿中断，
         * 因此实体按键仍需 10ms 采样节拍；其余业务任务均由事件/通知驱动。 */
        bits = 0U;
        (void)xTaskNotifyWait(0U, 0xFFFFFFFFUL, &bits, pdMS_TO_TICKS(10U));

        if (Key_Scan(&key_event))
        {
            log_printf("[KEY] id=%u evt=%u\r\n",
                       (unsigned)key_event.id,
                       (unsigned)key_event.type);

            KeyTask_SendPowerEvent(&key_event);
        }
    }
}
