#include "user_UITask.h"

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"

#include "key.h"
#include "log.h"
#include "lumen_port.h"
#include "user_TasksInit.h"

#define UI_INIT_RETRY_MS 1000U
#define UI_WAIT_FOREVER  0xFFFFFFFFUL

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

        /* 消费本周期内所有按键事件（事件已在队列中，Lumen_HandleKeyEvent 只入 LUMEN 队列）。 */
        while (xQueueReceive(ui_key_queue, &key_event, 0U) == pdPASS)
        {
            Lumen_HandleKeyEvent(&key_event);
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
