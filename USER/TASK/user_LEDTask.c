/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_LEDTask.h"
#include "main.h"
#include "led_app.h"
#include "FreeRTOS.h"
#include "queue.h"

/*
 * LED 刷新任务：
 *   1. 等待 HardwareInitTask 完成 LED 初始化；
 *   2. 执行开机闪灯（红/绿/蓝各闪 3 次）并进入彩虹灯效；
 *   3. 周期调用 LED_App_Update()，同时处理 LED_cmd_queue 中的灯效命令。
 */
void LEDTask(void *argument)
{
    (void)argument;

    LED_EVT_t cmd;

    User_Tasks_WaitForHardwareReady();

    /* 开机闪灯提示，结束后进入默认彩虹灯效。 */
    LED_App_BootBlink();
    LED_CMD_OnEvent(LED_EVT_RAINBOW);

    for (;;)
    {
        if (xQueueReceive(LED_cmd_queue, &cmd, 0) == pdPASS)
        {
            LED_CMD_OnEvent(cmd);
        }

        LED_App_Update();

        vTaskDelay(pdMS_TO_TICKS(10U));
    }
}
