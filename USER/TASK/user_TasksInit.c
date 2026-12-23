/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"

#include "main.h"
#include "tim.h"
#include "usart.h"
#include "log.h"
#include "key.h"
#include "led_app.h"

/*
 * FreeRTOS 任务总装配入口（STM32F407VET6 / Cortex-M4F）。
 *
 * 当前阶段为 bring-up 验证任务：
 *   - USART2 日志（log_printf）
 *   - 四按键扫描（SW/KEY_LEFT/KEY_OK/KEY_RIGHT）
 *   - TIM2 CH2/CH3/CH4 RGB LED 效果刷新
 *
 * 后续从 music_blu_ai 移植业务任务时，在这里补充队列、信号量和正式任务，
 * 并用正式任务替换 SystemTask。
 */

volatile uint8_t g_system_hw_ready = 0U;

static TaskHandle_t s_system_task_handle = NULL;

static void SystemTask(void *argument)
{
    (void)argument;

    static const LED_EVT_t s_led_cycle[] = {
        LED_EVT_STATIC_RED,
        LED_EVT_STATIC_GREEN,
        LED_EVT_STATIC_BLUE,
        LED_EVT_BREATH_GREEN,
        LED_EVT_RAINBOW,
    };
    uint32_t led_index = 0U;
    uint32_t heartbeat = 0U;
    key_event_t key_evt;
    TickType_t last_wake;

    /* 调度器启动后初始化 LED/按键（依赖 HAL 外设已初始化，且可在任务中安全调用）。 */
    LED_App_Init();
    Key_Init();
    LED_CMD_OnEvent(LED_EVT_RAINBOW);

    User_Tasks_SetHardwareReady();
    log_printf("[BOOT] sysclk=%lu heap=%lu\r\n",
               (unsigned long)SystemCoreClock,
               (unsigned long)xPortGetFreeHeapSize());

    last_wake = xTaskGetTickCount();
    for (;;)
    {
        if (Key_Scan(&key_evt))
        {
            log_printf("[KEY] id=%u evt=%u\r\n",
                       (unsigned)key_evt.id,
                       (unsigned)key_evt.type);

            if (key_evt.type == KEY_EVT_CLICK)
            {
                LED_CMD_OnEvent(s_led_cycle[led_index]);
                led_index = (led_index + 1U) % (sizeof(s_led_cycle) / sizeof(s_led_cycle[0]));
            }
        }

        LED_App_Update();

        if (++heartbeat >= 100U)
        {
            heartbeat = 0U;
            log_printf("[RTOS] tick=%lu heap=%lu\r\n",
                       (unsigned long)xTaskGetTickCount(),
                       (unsigned long)xPortGetFreeHeapSize());
        }

        vTaskDelayUntil(&last_wake, pdMS_TO_TICKS(10U));
    }
}

void User_Tasks_SetHardwareReady(void)
{
    g_system_hw_ready = 1U;
}

void User_Tasks_WaitForHardwareReady(void)
{
    while (g_system_hw_ready == 0U)
    {
        vTaskDelay(pdMS_TO_TICKS(10U));
    }
}

void User_Tasks_Init(void)
{
    g_system_hw_ready = 0U;

    /* 日志使用 USART2（PD5/PD6，115200）。 */
    log_init(&huart2);

    if (xTaskCreate(SystemTask,
                    "SystemTask",
                    384U,
                    NULL,
                    tskIDLE_PRIORITY + 2U,
                    &s_system_task_handle) != pdPASS)
    {
        Error_Handler();
    }
}
