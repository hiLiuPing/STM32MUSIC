/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_AppDataTask.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "data_app.h"
#include "sensors_app.h"
#include "log.h"

/*
 * 应用数据任务（STM32F407 移植版）。
 *
 * 参考 music_blu_ai 的 AppDataTask 数据节拍：
 *   - 30ms：读取 LIS3DH 运动数据，写入双缓冲并做倾斜/跌倒判定；
 *   - 1s  ：读取 SHT40 温湿度、MAX17048 电量/电压，更新 RTC 时间双缓冲；
 *   - 数据日志输出函数位于 data_app.c。
 */

void AppDataTask(void *argument)
{
    (void)argument;

    TickType_t last_wake_time;
    TickType_t last_1s_tick;
    TickType_t last_mem_tick;
    const TickType_t one_second_ticks = pdMS_TO_TICKS(1000);
    TiltKey_t last_tilt = MSG_TILT_NONE;

    User_Tasks_WaitForHardwareReady();
    last_wake_time = xTaskGetTickCount();
    last_1s_tick = last_wake_time;
    last_mem_tick = last_wake_time;

    log_printf("[AppData] started");

    for (;;)
    {
        TickType_t now = xTaskGetTickCount();

        /* 30ms：更新运动传感器原始数据并切换双缓冲。 */
        Update_Motion(&g_sensors_motion);
        Motion_SwapBuffer(&g_sensors_motion);

        /* 姿态与跌倒判定（与参考工程算法一致）。 */
        {
            TiltKey_t tilt = TiltKey_Update(&g_sensors_motion);
            if (tilt != last_tilt)
            {
                if (tilt != MSG_TILT_NONE)
                {
                    log_printf("[IMU] tilt evt=%d", (int)tilt);
                }
                last_tilt = tilt;
            }

            if (FallDetect_Check(&g_sensors_motion) == MSG_FALL_DOWN)
            {
                log_printf("[IMU] fall detected");
            }
        }

        /* 1s：更新环境、电池与 RTC 时间数据，并输出传感器数据。 */
        if ((TickType_t)(now - last_1s_tick) >= one_second_ticks)
        {
            last_1s_tick += one_second_ticks;

            Update_Env(&g_sensors_environment);
            Update_Battery(&g_sensors_battery);
            RTC_ReadToBuffer();
            Buffer_Swap();

            AppData_LogEnvBattery();
            AppData_LogMotionTime();
        }

        /* 每 10s：打印堆剩余/历史最低值与各任务栈历史最低水位（单位：字，1 字=4 字节），
         * 用于评估 RAM 余量，后续可据此收紧任务栈和 configTOTAL_HEAP_SIZE。 */
        if ((TickType_t)(now - last_mem_tick) >= pdMS_TO_TICKS(10000))
        {
            last_mem_tick = now;
            log_printf("[MEM] heap free=%lu min=%lu stk ui=%lu sto=%lu aud=%lu app=%lu key=%lu km=%lu led=%lu\r\n",
                       (unsigned long)xPortGetFreeHeapSize(),
                       (unsigned long)xPortGetMinimumEverFreeHeapSize(),
                       (unsigned long)uxTaskGetStackHighWaterMark(UITaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(StorageTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(AudioTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(AppDataTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(KeyTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(KeyManllegeTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(LEDTaskHandle));
        }

        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(30));
    }
}
