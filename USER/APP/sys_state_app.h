#ifndef __SYS_STATE_APP_H__
#define __SYS_STATE_APP_H__

/*
 * 系统状态中心（APP 层）：
 *   1. 用分类结构体保存屏幕亮/灭、充电/充满/低电量/高温、蓝牙连接/播放、
 *      内部 MP3 软解 播放/暂停/停止 等状态；
 *   2. 根据状态与当前音源仲裁目标 LED 灯效；
 *   3. 把引脚/环境状态变化与按键操作提示统一编码为事件位，
 *      经 sys_evt_queue（uint32_t 位掩码）投递给 UI 任务。
 *
 * 引脚约定（Core/Inc/main.h，GPIOE 输入）：
 *   PWR_IN   (PE13): 低 = USB 电源插入，高 = 未插入
 *   BAT_CHG  (PE12): 低 = 充电中（开漏低有效），高 = 已充满/未充电
 *                    （仅在 USB 插入时有意义；与旧版固件判定一致）
 *   CONNECT  (PE1) : 高 = 蓝牙已连接，低 = 断开
 *   MUSIC_ON (PE4) : 高 = 蓝牙正在播放，低 = 暂停
 *
 * 事件流：
 *   RTC 1Hz 中断采样引脚变化 -> SYS_STATE_EVT_PIN_POLL
 *   -> UI 任务调用 SysState_ApplyPins() 派生具体事件并更新状态
 *   按键任务/页面 -> SYS_STATE_EVT_HINT_*（界面弹窗提示）
 */

#include <stdbool.h>
#include <stdint.h>

#include "led_app.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- 引脚电平位（SysState_ReadPins 返回值） ---- */
#define SYS_PIN_USB_IN       (1U << 0)      /* PWR_IN 为低：USB 已插入 */
#define SYS_PIN_CHG          (1U << 1)      /* BAT_CHG 为低：充电中 */
#define SYS_PIN_BT_CONNECT   (1U << 2)      /* CONNECT 为高：蓝牙已连接 */
#define SYS_PIN_BT_PLAY      (1U << 3)      /* MUSIC_ON 为高：蓝牙播放中 */

/* ---- 状态变化 / 提示事件位（sys_evt_queue 消息） ---- */
#define SYS_STATE_EVT_USB_IN         (1UL << 0)
#define SYS_STATE_EVT_USB_OUT        (1UL << 1)
#define SYS_STATE_EVT_CHG_START      (1UL << 2)
#define SYS_STATE_EVT_CHG_FULL       (1UL << 3)
#define SYS_STATE_EVT_BT_CONNECT     (1UL << 4)
#define SYS_STATE_EVT_BT_DISCONNECT  (1UL << 5)
#define SYS_STATE_EVT_BT_PLAY        (1UL << 6)
#define SYS_STATE_EVT_BT_PAUSE       (1UL << 7)
#define SYS_STATE_EVT_BAT_LOW        (1UL << 8)
#define SYS_STATE_EVT_HIGH_TEMP      (1UL << 9)

#define SYS_STATE_EVT_HINT_PLAY      (1UL << 12)
#define SYS_STATE_EVT_HINT_PAUSE     (1UL << 13)
#define SYS_STATE_EVT_HINT_PREV      (1UL << 14)
#define SYS_STATE_EVT_HINT_NEXT      (1UL << 15)
#define SYS_STATE_EVT_HINT_VOL_UP    (1UL << 16)
#define SYS_STATE_EVT_HINT_VOL_DOWN  (1UL << 17)
#define SYS_STATE_EVT_HINT_BT_OFF    (1UL << 18)   /* 蓝牙自动关闭定时到期 */

/* 中断 -> UI：引脚电平发生变化，UI 需重新采样并派生具体事件 */
#define SYS_STATE_EVT_PIN_POLL       (1UL << 31)

/* 低电量 / 高温门限（带回差） */
#define SYS_STATE_LOW_SOC_ON         15.0f
#define SYS_STATE_LOW_SOC_OFF        20.0f
#define SYS_STATE_HIGH_TEMP_ON       45.0f
#define SYS_STATE_HIGH_TEMP_OFF      40.0f

/* 充满判定（带回差）：插电充电中 SoC 达到 98% 即视为充满（停充电动画/彩虹灯，
 * 发 CHG_FULL 事件），回落到 96% 以下才恢复“充电中”。 */
#define SYS_STATE_FULL_SOC_ON        98.0f
#define SYS_STATE_FULL_SOC_OFF       96.0f

/* ---- 分类状态结构体 ---- */
typedef struct
{
    bool on;            /* 屏幕点亮 */
    bool dimmed;        /* 亮屏但变暗（即将自动息屏） */
} sys_screen_state_t;

typedef struct
{
    bool usb_in;        /* USB 电源已插入 */
    bool charging;      /* 充电中 */
    bool full;          /* 电池已充满 */
    bool low;           /* 低电量 */
    bool high_temp;     /* 高温 */
} sys_battery_state_t;

typedef struct
{
    bool connected;     /* 蓝牙已连接 */
    bool playing;       /* 蓝牙播放中（false = 暂停 / 未播放） */
} sys_bt_state_t;

typedef struct
{
    bool playing;       /* 内部 MP3 软解播放中 */
    bool paused;        /* 内部 MP3 软解已暂停 */
    bool stopped;       /* 内部 MP3 软解已停止 */
} sys_mp3_state_t;

typedef struct
{
    sys_screen_state_t  screen;
    sys_battery_state_t battery;
    sys_bt_state_t      bt;
    sys_mp3_state_t     mp3;
} sys_state_t;

/* ---- 接口 ---- */

/* 清空全部状态（模块初始化）。 */
void SysState_Init(void);

/* 读取四路状态引脚电平（位定义 SYS_PIN_*）。仅读 GPIO 寄存器，可在中断上下文调用。 */
uint8_t SysState_ReadPins(void);

/* 上电基线：读取当前引脚填充状态结构体，不产生任何事件（UI 启动时调用一次）。 */
void SysState_InitFromPins(void);

/* 重新采样引脚并与上次状态比对，更新状态结构体，返回产生的 SYS_STATE_EVT_* 位掩码。
 * 单写者：仅 UI 任务上下文调用。 */
uint32_t SysState_ApplyPins(void);

/* 按当前电量/温度刷新低电量、高温与“充满”状态（带回差），返回产生的
 * SYS_STATE_EVT_* 位掩码。SoC 达到 98% 时也会把充电中切为已充满并报 CHG_FULL。 */
uint32_t SysState_ApplyEnv(float soc, float temp);

/* 更新内部 MP3 软解状态（由 UI 任务同步 MusicMgr 状态快照）。 */
void SysState_UpdateMp3(bool playing, bool paused);

/* 更新屏幕亮/息屏状态（由 UI 任务每帧同步）。 */
void SysState_UpdateScreen(bool on, bool dimmed);

/* 屏幕当前是否点亮（power == ON，含变暗阶段）。可在其它任务中无锁读取，
 * 用于息屏时暂停 FFT / 运动采样等与界面相关的处理，亮屏后恢复。 */
bool SysState_IsScreenOn(void);

/* 直接读取 MUSIC_ON 引脚：true = 蓝牙模块正在播放音乐。仅读 GPIO，可在任意上下文调用。 */
bool SysState_BtMusicOn(void);

/* 读取当前状态快照（短临界区拷贝，其他任务可调用）。 */
void SysState_Get(sys_state_t *out);

/* 根据当前状态与音源仲裁目标灯效：bt_source=true 表示当前音源为蓝牙外部输入。 */
LED_EVT_t SysState_ComputeLed(bool bt_source);

/* 当前是否正在充电（充电中 LED 彩虹 + 电池图标动画，UI 需较高刷新节拍）。 */
bool SysState_Charging(void);

/* 电池图标是否需要周期重绘（充电中动画 / 低电量闪烁）。 */
bool SysState_BatteryAnimating(void);

#ifdef __cplusplus
}
#endif

#endif /* __SYS_STATE_APP_H__ */
