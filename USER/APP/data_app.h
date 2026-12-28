#ifndef __DATA_APP_H__
#define __DATA_APP_H__

/*
 * 数据中枢头文件（STM32F407 移植版）。
 * 负责时间双缓冲、姿态判定等传感器/时间相关数据的对外接口与日志输出。
 */

#include "FreeRTOS.h"
#include "main.h"
#include "queue.h"
#include "sensors_app.h"
#include "task.h"

/* 姿态判定阈值。 */
#define RAD2DEG         57.29578f
#define ANGLE_TH        25.0f
#define ANGLE_HYST      20.0f
#define HOLD_COUNT      5

#define FALL_THRESHOLD  0.2f
#define FALL_TRIG_CNT   5

#define BUF_NUM 2

/* RTC 时间快照。 */
typedef struct {
    uint16_t year;
    uint8_t month;
    uint8_t date;
    uint8_t hour;
    uint8_t min;
    uint8_t sec;
} time_t;

/* 时间双缓冲与格式化。 */
void Time_Init(void);
void Time_Get(time_t *out);
uint8_t Time_GetColon(void);
void Time_BlinkUpdate(void);
void RTC_ReadToBuffer(void);
void Buffer_Swap(void);
void Time_Format(char *out);

/* 设置 RTC 日历时间（年 2000~2099，月日时分秒范围校验），内部计算星期。
 * 返回 0 成功，负值失败。 */
int RTC_SetDateTime(uint16_t year, uint8_t month, uint8_t day,
                    uint8_t hour, uint8_t minute, uint8_t second);

/* 原始输入事件。 */
typedef enum {
    MSG_TILT_NONE = 0,
    MSG_TILT_UP,
    MSG_TILT_DOWN,
    MSG_TILT_LEFT,
    MSG_TILT_RIGHT,
    MSG_BLUETOOTH_CONNECT,
    MSG_BLUETOOTH_DISCONNECT,
    MSG_MUSIC_PLAY,
    MSG_MUSIC_STOP,
    MSG_PWER_IN,
    MSG_PWER_OUT,
    MSG_PWER_CHAGNE,
    MSG_PWER_FULL,
    MSG_FALL_DOWN,
    MSG_TILT_SHAKE_VERTICAL,
    MSG_TILT_SHAKE_HORIZONTAL,
} TiltKey_t;

/* 当前原始方向，供调试或其它模块只读。 */
extern TiltKey_t current_raw_direction;

/* 数据中枢接口。 */
void DataApp_Init(void);

/* 传感器/时间数据日志输出。 */
void AppData_LogEnvBattery(void);
void AppData_LogMotionTime(void);

/* 运动判定入口。 */
TiltKey_t TiltKey_Update(motion_module_t *motion);
TiltKey_t FallDetect_Check(motion_module_t *motion);

#endif
