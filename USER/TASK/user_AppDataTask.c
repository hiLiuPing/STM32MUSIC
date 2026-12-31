/* Private includes -----------------------------------------------------------*/
#include "user_TasksInit.h"
#include "user_AppDataTask.h"
#include "main.h"
#include "FreeRTOS.h"
#include "task.h"
#include "data_app.h"
#include "sensors_app.h"
#include "sys_state_app.h"
#include "settings_store_app.h"
#include "audio_source_app.h"
#include "music_manager.h"
#include "user_UITask.h"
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

/* 陀螺仪手势有效窗口：任意按键单击后 2s 内有效；手势命令成功下发后刷新。
 * 仅在 AppDataTask 内读写（KeyManllegeTask 通过 APPDATA_NOTIFY_KEY_CLICK 通知）。 */
static TickType_t s_gyro_window_tick = 0U;
static bool s_gyro_window_valid = false;

static bool AppData_GyroWindowValid(TickType_t now)
{
    if (!s_gyro_window_valid)
    {
        return false;
    }
    return (TickType_t)(now - s_gyro_window_tick) <= pdMS_TO_TICKS(APPDATA_GYRO_WINDOW_MS);
}

/* 陀螺仪控制生效条件：屏幕点亮 且 当前音源正在播放音乐
 * （蓝牙音源看 MUSIC_ON 引脚派生的 bt.playing；内部软解看 MusicMgr 状态 mp3.playing）。 */
static bool AppData_GyroControlActive(bool screen_on)
{
    sys_state_t st;

    if (!screen_on)
    {
        return false;
    }
    SysState_Get(&st);
    if (AudioSource_IsBt())
    {
        return st.bt.playing;
    }
    return st.mp3.playing;
}

/* 姿态事件 -> 媒体控制命令（映射与 music_blu_ai 一致）：上/下=音量+/-，左/右=下一曲/上一曲。 */
static bool AppData_PostGyroMediaCmd(TiltKey_t tilt)
{
    MediaCtrlCmd_t cmd;
    MediaCtrlCmd_t stale;

    switch (tilt)
    {
    case MSG_TILT_UP:
        cmd = MEDIA_CTRL_VOL_UP;
        break;
    case MSG_TILT_DOWN:
        cmd = MEDIA_CTRL_VOL_DOWN;
        break;
    case MSG_TILT_RIGHT:
        cmd = MEDIA_CTRL_PREV;
        break;
    case MSG_TILT_LEFT:
        cmd = MEDIA_CTRL_NEXT;
        break;
    default:
        return false;
    }

    if (media_cmd_queue == NULL)
    {
        return false;
    }
    if (xQueueSend(media_cmd_queue, &cmd, 0U) != pdPASS)
    {
        (void)xQueueReceive(media_cmd_queue, &stale, 0U);
        (void)xQueueSend(media_cmd_queue, &cmd, 0U);
    }
    if (UITaskHandle != NULL)
    {
        (void)xTaskNotify(UITaskHandle, UI_NOTIFY_MEDIA_CMD, eSetBits);
    }
    return true;
}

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
        bool screen_on = SysState_IsScreenOn();

        /* 设置延迟保存：到达 3s 截止时间后写内部 Flash（在任务上下文执行，不阻塞 UI） */
        SettingsStore_Service();

        /* 30ms：更新运动传感器原始数据并切换双缓冲，随后做姿态/跌倒判定。
         * 运动/倾斜仅服务于界面交互，息屏时暂停 I2C 高频采样，亮屏自动恢复。 */
        if (screen_on)
        {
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
                        if (AppData_GyroControlActive(screen_on) &&
                            AppData_GyroWindowValid(now) &&
                            AppData_PostGyroMediaCmd(tilt))
                        {
                            /* 手势命令发送成功：刷新 2s 有效窗口 */
                            s_gyro_window_tick = now;
                            s_gyro_window_valid = true;
                            log_printf("[IMU] gyro tilt=%d -> media cmd\r\n", (int)tilt);
                        }
                        else
                        {
                            log_printf("[IMU] tilt evt=%d ignored\r\n", (int)tilt);
                        }
                    }
                    last_tilt = tilt;
                }

                if (FallDetect_Check(&g_sensors_motion) == MSG_FALL_DOWN)
                {
                    log_printf("[IMU] fall detected");
                }
            }
        }
        else
        {
            last_motion_tick = now;
            last_tilt = MSG_TILT_NONE;
        }

        /* 1s：更新环境、电池与 RTC 时间数据 */
        if ((int32_t)(now - (last_1s_tick + second_period)) >= 0)
        {
            last_1s_tick = now;

            Update_Env(&g_sensors_environment);
            Update_Battery(&g_sensors_battery);
            RTC_ReadToBuffer();
            Buffer_Swap();

            /* 环境/运动日志仅亮屏时输出，息屏减少 UART 流量与格式化开销 */
            if (screen_on)
            {
                AppData_LogEnvBattery();
                AppData_LogMotionTime();
            }
        }

        /* 每 10s：打印堆剩余/历史最低值与各任务栈历史最低水位（单位：字，1 字=4 字节） */
        if ((int32_t)(now - (last_mem_tick + mem_period)) >= 0)
        {
            last_mem_tick = now;
            log_printf("[MEM] heap free=%lu min=%lu stk ui=%lu sto=%lu aud=%lu app=%lu key=%lu km=%lu led=%lu fft=%lu msk=%lu\r\n",
                       (unsigned long)xPortGetFreeHeapSize(),
                       (unsigned long)xPortGetMinimumEverFreeHeapSize(),
                       (unsigned long)uxTaskGetStackHighWaterMark(UITaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(StorageTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(AudioTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(AppDataTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(KeyTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(KeyManllegeTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(LEDTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(MusicFFTTaskHandle),
                       (unsigned long)uxTaskGetStackHighWaterMark(MusicTaskHandle));
        }

        /* 计算最近截止期并按剩余 tick 阻塞，等待定时到期或其它任务通知 */
        next = last_1s_tick + second_period;
        if (screen_on && ((int32_t)((last_motion_tick + motion_period) - next) < 0))
        {
            next = last_motion_tick + motion_period;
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
            /* 任意按键单击：开启/刷新陀螺仪手势有效窗口（2s） */
            if ((notify_bits & APPDATA_NOTIFY_KEY_CLICK) != 0U)
            {
                s_gyro_window_tick = xTaskGetTickCount();
                s_gyro_window_valid = true;
            }
        }
        else
        {
            /* 若处理耗时超过周期，直接让出一拍，避免在同一个 tick 空转 */
            taskYIELD();
        }
    }
}
