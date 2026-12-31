#include "data_app.h"

#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "log.h"

/*
 * DataApp（STM32F407 移植版）。
 * 数据中枢，只保留传感器与时间相关功能：
 *   1. RTC 时间双缓冲（time_buf + Buffer_Swap），供时钟/UI 读取；
 *   2. 姿态判定（TiltKey_Update / FallDetect_Check），基于 LIS3DH 运动数据；
 *   3. 传感器/时间数据日志输出（AppData_LogEnvBattery / AppData_LogMotionTime）。
 */

extern RTC_HandleTypeDef hrtc;

TiltKey_t current_raw_direction = MSG_TILT_NONE;

static time_t time_buf[BUF_NUM];
static volatile uint8_t time_write_idx = 0U;
static volatile uint8_t time_read_idx  = 1U;
static uint8_t colon = 1U;

/**
 * @brief  翻转时钟冒号的闪烁状态
 * @retval None
 */
void Time_BlinkUpdate(void)
{
    colon = (colon != 0U) ? 0U : 1U;
}

/**
 * @brief  从 RTC 读取当前时间并写入写缓冲
 * @retval None
 */
void RTC_ReadToBuffer(void)
{
    RTC_TimeTypeDef sTime = {0};
    RTC_DateTypeDef sDate = {0};

    if (HAL_RTC_GetTime(&hrtc, &sTime, RTC_FORMAT_BIN) != HAL_OK)
    {
        return;
    }
    if (HAL_RTC_GetDate(&hrtc, &sDate, RTC_FORMAT_BIN) != HAL_OK)
    {
        return;
    }

    time_buf[time_write_idx].year  = (uint16_t)(2000U + sDate.Year);
    time_buf[time_write_idx].month = (uint8_t)sDate.Month;
    time_buf[time_write_idx].date  = (uint8_t)sDate.Date;
    time_buf[time_write_idx].hour  = (uint8_t)sTime.Hours;
    time_buf[time_write_idx].min   = (uint8_t)sTime.Minutes;
    time_buf[time_write_idx].sec   = (uint8_t)sTime.Seconds;
}

/**
 * @brief  计算公历星期（Monday=1 .. Sunday=7，与 RTC_WEEKDAY_* 一致）
 */
static uint8_t RTC_CalcWeekDay(uint16_t year, uint8_t month, uint8_t day)
{
    static const uint8_t t[12] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    uint32_t y = year;
    uint32_t w;

    if (month < 3U)
    {
        y -= 1U;
    }
    w = (y + y / 4U - y / 100U + y / 400U + (uint32_t)t[month - 1U] + (uint32_t)day) % 7U;
    return (w == 0U) ? (uint8_t)RTC_WEEKDAY_SUNDAY : (uint8_t)w;
}

/**
 * @brief  设置 RTC 日历时间（同时写入时间与日期）
 * @retval 0 成功，-1 参数非法，-2 写时间失败，-3 写日期失败
 */
int RTC_SetDateTime(uint16_t year, uint8_t month, uint8_t day,
                    uint8_t hour, uint8_t minute, uint8_t second)
{
    RTC_TimeTypeDef sTime = {0};
    RTC_DateTypeDef sDate = {0};

    if ((year < 2000U) || (year > 2099U) ||
        (month < 1U) || (month > 12U) ||
        (day < 1U) || (day > 31U) ||
        (hour > 23U) || (minute > 59U) || (second > 59U))
    {
        log_printf("[RTC] set invalid args\r\n");
        return -1;
    }

    sTime.Hours = hour;
    sTime.Minutes = minute;
    sTime.Seconds = second;
    sTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
    sTime.StoreOperation = RTC_STOREOPERATION_RESET;

    sDate.Year = (uint8_t)(year - 2000U);
    sDate.Month = month;
    sDate.Date = day;
    sDate.WeekDay = RTC_CalcWeekDay(year, month, day);

    if (HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BIN) != HAL_OK)
    {
        log_printf("[RTC] set time failed\r\n");
        return -2;
    }
    if (HAL_RTC_SetDate(&hrtc, &sDate, RTC_FORMAT_BIN) != HAL_OK)
    {
        log_printf("[RTC] set date failed\r\n");
        return -3;
    }
    log_printf("[RTC] set %04u-%02u-%02u %02u:%02u:%02u wday=%u\r\n",
               (unsigned)year, (unsigned)month, (unsigned)day,
               (unsigned)hour, (unsigned)minute, (unsigned)second,
               (unsigned)sDate.WeekDay);
    return 0;
}

/**
 * @brief  交换时间双缓冲读写索引
 * @retval None
 */
void Buffer_Swap(void)
{
    uint8_t tmp = time_write_idx;
    time_write_idx = time_read_idx;
    time_read_idx = tmp;
}

/**
 * @brief  读取当前时间快照
 * @param  out: 输出时间结构体
 * @retval None
 */
void Time_Get(time_t *out)
{
    if (out == NULL)
    {
        return;
    }

    *out = time_buf[time_read_idx];
}

/**
 * @brief  读取当前冒号闪烁状态
 * @retval 1 表示显示冒号，0 表示空格
 */
uint8_t Time_GetColon(void)
{
    return colon;
}

/**
 * @brief  初始化时间双缓冲
 * @retval None
 */
void Time_Init(void)
{
    time_buf[0] = (time_t){0};
    time_buf[1] = (time_t){0};
    time_write_idx = 0U;
    time_read_idx  = 1U;
    colon = 1U;
}

/**
 * @brief  把当前时间格式化为字符串
 * @param  out: 输出缓存，至少 6 字节
 * @retval None
 */
void Time_Format(char *out)
{
    time_t t;
    uint8_t col;

    if (out == NULL)
    {
        return;
    }

    Time_Get(&t);
    col = Time_GetColon();

    if (col)
    {
        sprintf(out, "%02d:%02d", t.hour, t.min);
    }
    else
    {
        sprintf(out, "%02d %02d", t.hour, t.min);
    }
}

/**
 * @brief  数据中枢初始化
 * @retval None
 */
void DataApp_Init(void)
{
    Time_Init();
    current_raw_direction = MSG_TILT_NONE;
    log_printf("[DataApp] init ok");
}

/**
 * @brief  把浮点值放大 10 倍并四舍五入，避免日志输出依赖浮点 printf
 * @param  v: 输入浮点值
 * @retval 放大 10 倍后的整数值
 */
static int32_t AppData_Scale10(float v)
{
    return (int32_t)(v * 10.0f + ((v >= 0.0f) ? 0.5f : -0.5f));
}

/**
 * @brief  输出温湿度与电池数据
 * @retval None
 */
void AppData_LogEnvBattery(void)
{
    sensor_snapshot_t snap;
    int32_t t10;
    int32_t h10;
    int32_t s10;
    int32_t vbat_mv;
    int32_t ta;
    int32_t ha;
    int32_t sa;
    const char *ts;
    const char *hs;
    const char *ss;

    Sensors_GetSnapshot(&snap);
    t10 = AppData_Scale10(snap.temp);
    h10 = AppData_Scale10(snap.hum);
    s10 = AppData_Scale10(snap.soc);
    vbat_mv = (int32_t)(snap.voltage * 1000.0f + 0.5f);
    ta = (t10 < 0) ? -t10 : t10;
    ha = (h10 < 0) ? -h10 : h10;
    sa = (s10 < 0) ? -s10 : s10;
    ts = (t10 < 0) ? "-" : "";
    hs = (h10 < 0) ? "-" : "";
    ss = (s10 < 0) ? "-" : "";

    // log_printf("[ENV] temp=%s%d.%d hum=%s%d.%d",
    //            ts, (int)(ta / 10), (int)(ta % 10),
    //            hs, (int)(ha / 10), (int)(ha % 10));
    // log_printf("[BAT] soc=%s%d.%d vbat=%dmV",
    //            ss, (int)(sa / 10), (int)(sa % 10), (int)vbat_mv);
}

/**
 * @brief  输出运动数据与时间
 * @retval None
 */
void AppData_LogMotionTime(void)
{
    uint8_t buf = g_sensors_motion.buf_idx;
    char time_str[16] = "00:00";

    Time_Format(time_str);
    // log_printf("[IMU] x=%d y=%d z=%d tilt=%d",
    //            (int)g_sensors_motion.x[buf],
    //            (int)g_sensors_motion.y[buf],
    //            (int)g_sensors_motion.z[buf],
    //            (int)current_raw_direction);
    // log_printf("[TIME] %s", time_str);
}

/* =========================================================================
 * 运动/姿态判定（与 music_blu_ai 保持一致）
 * ========================================================================= */
TiltKey_t TiltKey_Update(motion_module_t *motion)
{
    enum {
        TILT_SHAKE_AXIS_NONE = 0,
        TILT_SHAKE_AXIS_HORIZONTAL,
        TILT_SHAKE_AXIS_VERTICAL
    };
    const TickType_t shake_window_ticks = pdMS_TO_TICKS(2000U);
    const TickType_t shake_lock_ticks = pdMS_TO_TICKS(600U);
    const TickType_t single_tilt_delay_ticks = pdMS_TO_TICKS(400U);
    uint8_t buf = motion->buf_idx;
    int16_t raw_x = motion->x[buf];
    int16_t raw_y = motion->y[buf];
    int16_t raw_z = motion->z[buf];

    float ax = raw_x * 0.001f;
    float ay = raw_y * 0.001f;
    float az = raw_z * 0.001f;

    static float fx = 0, fy = 0, fz = 0;
    fx = fx * 0.7f + ax * 0.3f;
    fy = fy * 0.7f + ay * 0.3f;
    fz = fz * 0.7f + az * 0.3f;

    float pitch = atan2f(fx, sqrtf(fy * fy + fz * fz)) * RAD2DEG;
    float roll  = atan2f(fy, sqrtf(fx * fx + fz * fz)) * RAD2DEG;

    current_raw_direction = MSG_TILT_NONE;

    if (pitch > ANGLE_TH)
    {
        current_raw_direction = MSG_TILT_LEFT;
    }
    else if (pitch < -ANGLE_TH)
    {
        current_raw_direction = MSG_TILT_RIGHT;
    }
    else if (roll > ANGLE_TH)
    {
        current_raw_direction = MSG_TILT_UP;
    }
    else if (roll < -ANGLE_TH)
    {
        current_raw_direction = MSG_TILT_DOWN;
    }

    static TiltKey_t last_stable_key = MSG_TILT_NONE;
    static uint8_t stable_cnt = 0;
    static TiltKey_t output_locked_key = MSG_TILT_NONE;
    static TiltKey_t last_shake_horizontal_key = MSG_TILT_NONE;
    static TiltKey_t last_shake_vertical_key = MSG_TILT_NONE;
    static uint8_t horizontal_shake_cnt = 0;
    static uint8_t vertical_shake_cnt = 0;
    static TickType_t horizontal_shake_start = 0;
    static TickType_t vertical_shake_start = 0;
    static TickType_t horizontal_shake_locked_until = 0;
    static TickType_t vertical_shake_locked_until = 0;
    static TiltKey_t pending_output_key = MSG_TILT_NONE;
    static TickType_t pending_output_start = 0;

    if (current_raw_direction == last_stable_key)
    {
        if (stable_cnt < HOLD_COUNT)
        {
            stable_cnt++;
        }
    }
    else
    {
        stable_cnt = 0;
        last_stable_key = current_raw_direction;
    }

    if (stable_cnt >= HOLD_COUNT)
    {
        if (current_raw_direction != MSG_TILT_NONE)
        {
            TickType_t now = xTaskGetTickCount();
            uint8_t axis = TILT_SHAKE_AXIS_NONE;
            TiltKey_t shake_event = MSG_TILT_NONE;

            if (current_raw_direction == MSG_TILT_LEFT || current_raw_direction == MSG_TILT_RIGHT)
            {
                axis = TILT_SHAKE_AXIS_HORIZONTAL;
            }
            else if (current_raw_direction == MSG_TILT_UP || current_raw_direction == MSG_TILT_DOWN)
            {
                axis = TILT_SHAKE_AXIS_VERTICAL;
            }

            if (axis == TILT_SHAKE_AXIS_HORIZONTAL)
            {
                if (horizontal_shake_locked_until != 0U &&
                    (TickType_t)(now - horizontal_shake_locked_until) < shake_lock_ticks)
                {
                    return MSG_TILT_NONE;
                }

                if (last_shake_horizontal_key == MSG_TILT_NONE)
                {
                    last_shake_horizontal_key = current_raw_direction;
                    horizontal_shake_cnt = 1U;
                    horizontal_shake_start = now;
                }
                else if (current_raw_direction != last_shake_horizontal_key)
                {
                    if ((TickType_t)(now - horizontal_shake_start) > shake_window_ticks)
                    {
                        horizontal_shake_cnt = 1U;
                        horizontal_shake_start = now;
                    }
                    else if (horizontal_shake_cnt < 255U)
                    {
                        horizontal_shake_cnt++;
                    }

                    last_shake_horizontal_key = current_raw_direction;

                    if (horizontal_shake_cnt >= 3U)
                    {
                        shake_event = MSG_TILT_SHAKE_HORIZONTAL;
                        horizontal_shake_cnt = 0U;
                        last_shake_horizontal_key = MSG_TILT_NONE;
                        horizontal_shake_start = now;
                        horizontal_shake_locked_until = now;
                    }
                }
            }
            else if (axis == TILT_SHAKE_AXIS_VERTICAL)
            {
                if (vertical_shake_locked_until != 0U &&
                    (TickType_t)(now - vertical_shake_locked_until) < shake_lock_ticks)
                {
                    return MSG_TILT_NONE;
                }

                if (last_shake_vertical_key == MSG_TILT_NONE)
                {
                    last_shake_vertical_key = current_raw_direction;
                    vertical_shake_cnt = 1U;
                    vertical_shake_start = now;
                }
                else if (current_raw_direction != last_shake_vertical_key)
                {
                    if ((TickType_t)(now - vertical_shake_start) > shake_window_ticks)
                    {
                        vertical_shake_cnt = 1U;
                        vertical_shake_start = now;
                    }
                    else if (vertical_shake_cnt < 255U)
                    {
                        vertical_shake_cnt++;
                    }

                    last_shake_vertical_key = current_raw_direction;

                    if (vertical_shake_cnt >= 3U)
                    {
                        shake_event = MSG_TILT_SHAKE_VERTICAL;
                        vertical_shake_cnt = 0U;
                        last_shake_vertical_key = MSG_TILT_NONE;
                        vertical_shake_start = now;
                        vertical_shake_locked_until = now;
                    }
                }
            }

            if (shake_event != MSG_TILT_NONE)
            {
                output_locked_key = shake_event;
                pending_output_key = MSG_TILT_NONE;
                return shake_event;
            }

            if (output_locked_key == MSG_TILT_NONE)
            {
                if (pending_output_key == MSG_TILT_NONE)
                {
                    pending_output_key = current_raw_direction;
                    pending_output_start = now;
                }
                else if (pending_output_key != current_raw_direction)
                {
                    pending_output_key = MSG_TILT_NONE;
                    pending_output_start = now;
                }
                else if ((TickType_t)(now - pending_output_start) >= single_tilt_delay_ticks)
                {
                    output_locked_key = current_raw_direction;
                    pending_output_key = MSG_TILT_NONE;
                    return current_raw_direction;
                }
            }
        }
    }

    if (fabs(pitch) < ANGLE_HYST && fabs(roll) < ANGLE_HYST)
    {
        output_locked_key = MSG_TILT_NONE;
        last_shake_horizontal_key = MSG_TILT_NONE;
        last_shake_vertical_key = MSG_TILT_NONE;
        pending_output_key = MSG_TILT_NONE;
    }

    return MSG_TILT_NONE;
}

TiltKey_t FallDetect_Check(motion_module_t *motion)
{
    uint8_t buf = motion->buf_idx;
    float ax = motion->x[buf] * 0.001f;
    float ay = motion->y[buf] * 0.001f;
    float az = motion->z[buf] * 0.001f;

    static float fx = 0, fy = 0, fz = 0;
    fx = fx * 0.7f + ax * 0.3f;
    fy = fy * 0.7f + ay * 0.3f;
    fz = fz * 0.7f + az * 0.3f;

    float acc_mag = sqrtf(fx * fx + fy * fy + fz * fz);

    static uint8_t fall_cnt = 0;
    static uint16_t init_cnt = 0;
    static uint8_t fall_trig_lock = 0;

    if (init_cnt < 20)
    {
        init_cnt++;
        fall_cnt = 0;
        fall_trig_lock = 0;
        return MSG_TILT_NONE;
    }

    if (acc_mag < 0.3f || acc_mag > 1.5f)
    {
        fall_cnt = 0;
        return MSG_TILT_NONE;
    }

    if (acc_mag < FALL_THRESHOLD)
    {
        fall_cnt++;
        if (fall_cnt >= FALL_TRIG_CNT && !fall_trig_lock)
        {
            fall_trig_lock = 1;
            fall_cnt = 0;
            return MSG_FALL_DOWN;
        }
    }
    else
    {
        fall_cnt = 0;
        fall_trig_lock = 0;
    }

    return MSG_TILT_NONE;
}
