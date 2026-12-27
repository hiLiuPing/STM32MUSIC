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
 * 参考 music_blu_ai 的 AppDataTask 节拍，但改为“等待任务通知 + 最近截止期超时”：
 *   - 30ms：读取 LIS3DH 运动数据，写入双缓冲并做倾斜/跌倒判定；
 *   - 1s  ：读取 SHT40 温湿度、MAX17048 电量/电压，更新 RTC 时间双缓冲；
 *   - 10s ：打印堆余量与各任务栈水位诊断。
 * 无外部通知时按最近截止期调用 xTaskNotifyWait 阻塞（配合 tickless idle 让 CPU 进入 WFI），
 * 其它任务也可通过 xTaskNotify(AppDataTaskHandle, ..., eSetBits) 立即唤醒采样。
 */

void AppDataTask(void *argument)
{
    (void)argument;

    const TickType_t motion_period = pdMS_TO_TICKS(30U);
    const TickType_t second_period = pdMS_TO_TICKS(1000U);
    const TickType_t mem_period = pdMS_TO_TICKS(10000U);

    TickType_t last_motion_tick;
    TickType_t last_1s_tick;
    TickType_t last_mem_tick;
    TiltKey_t last_tilt = MSG_TILT_NONE;

    User_Tasks_WaitForHardwareReady();
    last_motion_tick = xTaskGetTickCount();
    last_1s_tick = last_motion_tick;
    last_mem_tick = last_motion_tick;

    log_printf("[AppData] started");

    for (;;)
    {
        TickType_t now = xTaskGetTickCount();
        TickType_t next;
        TickType_t notify_bits;

        /* 30ms：更新运动传感器原始数据并切换双缓冲，随后做姿态/跌倒判定 */
        if ((int32_t)(now - (last_motion_tick + motion_period)) >= 0)
        {
            TiltKey_t tilt;

            last_motion_tick = now;
            Update_Motion(&g_sensors_motion);
            Motion_SwapBuffer(&g_sensors_motion);

            tilt = TiltKey_Update(&g_sensors_motion);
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

        /* 1s：更新环境、电池与 RTC 时间数据 */
        if ((int32_t)(now - (last_1s_tick + second_period)) >= 0)
        {
            last_1s_tick = now;

            Update_Env(&g_sensors_environment);
            Update_Battery(&g_sensors_battery);
            RTC_ReadToBuffer();
            Buffer_Swap();

            AppData_LogEnvBattery();
            AppData_LogMotionTime();
        }

        /* 每 10s：打印堆剩余/历史最低值与各任务栈历史最低水位（单位：字，1 字=4 字节） */
        if ((int32_t)(now - (last_mem_tick + mem_period)) >= 0)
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

        /* 计算最近截止期并按剩余 tick 阻塞，等待定时到期或其它任务通知 */
        next = last_motion_tick + motion_period;
        if ((int32_t)((last_1s_tick + second_period) - next) < 0)
        {
            next = last_1s_tick + second_period;
        }
        if ((int32_t)((last_mem_tick + mem_period) - next) < 0)
        {
            next = last_mem_tick + mem_period;
        }

        now = xTaskGetTickCount();
        if ((int32_t)(next - now) > 0)
        {
            notify_bits = 0U;
            (void)xTaskNotifyWait(0U, 0xFFFFFFFFUL, &notify_bits, (TickType_t)(next - now));
        }
        else
        {
            /* 若处理耗时超过周期，直接让出一拍，避免在同一个 tick 空转 */
            taskYIELD();
        }
    }
}
