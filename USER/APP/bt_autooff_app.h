#ifndef __BT_AUTOOFF_APP_H__
#define __BT_AUTOOFF_APP_H__

/*
 * 蓝牙自动关闭定时（APP 层）：
 *   - 仅在蓝牙音源模式生效；
 *   - MUSIC_ON 为高（正在播放）时停止并清除定时（视为用户正在使用蓝牙）；
 *   - 蓝牙模式下 MUSIC_ON 或 CONNECT 任意一个为低（暂停/停止/断链）时开启倒计时，
 *     倒计时到期由 UI 任务关闭蓝牙模块并切回 MP3 音源；
 *   - 任意按键操作重置倒计时；设置项 S_BT_AUTO_OFF 可配置 30~600 秒。
 *
 * 1Hz 节拍由 RTC 唤醒中断（STOP 模式下同样运行）调用 BtAutoOff_1HzIsr() 驱动，
 * 中断内只做纯逻辑与置位，不调用任何会阻塞/发送队列的接口；到期动作由 UI 任务
 * 通过 BtAutoOff_TakeExpired() 取出后执行。
 */

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BT_AUTOOFF_MIN_SEC      30U
#define BT_AUTOOFF_MAX_SEC      600U
#define BT_AUTOOFF_STEP_SEC     30U
#define BT_AUTOOFF_DEFAULT_SEC  180U

/* 初始化超时时间（合法范围外自动钳制）。 */
void BtAutoOff_Init(uint32_t timeout_sec);

/* 设置项变化时更新超时时间；若定时正在进行则以新时长重置剩余时间。 */
void BtAutoOff_SetTimeout(uint32_t timeout_sec);

/* 重新进入蓝牙音源（或蓝牙模块上电）时调用：清除自动关机锁存并重新开始监测。 */
void BtAutoOff_BtSourceEntered(void);

/* RTC 1Hz 节拍（可在中断上下文调用）：pins 为 SysState_ReadPins() 快照，
 * bt_mode 表示当前音源是否为蓝牙。返回 true 表示本次节拍恰好到期。 */
bool BtAutoOff_1HzIsr(uint8_t pins, bool bt_mode);

/* 任意按键事件调用：若定时正在进行则重置倒计时。 */
void BtAutoOff_KeyActivity(void);

/* UI 任务取走到期标志（读后清零）。 */
bool BtAutoOff_TakeExpired(void);

/* 当前剩余秒数（未计时返回 0），用于诊断/显示。 */
uint32_t BtAutoOff_RemainingSec(void);

#ifdef __cplusplus
}
#endif

#endif /* __BT_AUTOOFF_APP_H__ */
