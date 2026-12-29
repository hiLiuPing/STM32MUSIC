#ifndef LUMEN_PORT_H
#define LUMEN_PORT_H

/*
 * LUMEN 移植层（STM32F407 + FreeRTOS + HAL F4）。
 * 负责：ST7305 单色屏（SPI1, 384x168）初始化与刷屏、按键采样、RTC 时间、
 *       设置项存取占位，以及 LUMEN 的初始化和每帧驱动。
 */

#include <stdint.h>

#include "key.h"
#include "lm_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 初始化 LUMEN：初始化 ST7305 面板、绑定 lm_port_t 并启动根页面（app_boot）。
 * 需在 FreeRTOS 任务上下文中调用（内部会用到延时）。
 * 返回值：0 成功。
 */
int Lumen_PortInit(void);

/* 返回 LUMEN 实例（未初始化时为 NULL）。 */
lm_ui_t *Lumen_GetUi(void);

/* 当前顶层是否为 Music 页面且设置面板未打开（蓝牙按键分发判定用）。 */
bool Lumen_IsMusicControlActive(void);

/* 屏幕是否处于点亮且未变暗状态；息屏/变暗/亮屏过渡期间按键只用于唤醒屏幕，
 * 不做音乐控制或页面分发。 */
bool Lumen_IsDisplayAwake(void);

/*
 * 投递一个按键事件到 LUMEN：映射为 LM_KEY_* / LM_PRESS|LONG|REPEAT 后入队，
 * 由 LUMEN 按“弹窗 -> 全局手势 -> 当前页面”顺序消费。
 * 调用方：UITask 从 ui_key_queue 读取 KeyManllegeTask 分发的事件。
 */
void Lumen_HandleKeyEvent(const key_event_t *evt);

/* 执行一帧：处理页面动画/定时器与刷屏（按键已由 UITask 经 Lumen_HandleKeyEvent 投递）。 */
void Lumen_Tick(void);

/* 返回 UI 任务下一次需要醒来推进帧的等待毫秒数；
 * 0xFFFFFFFF 表示可无限期阻塞等待任务通知（息屏且无需定时检查时）。 */
uint32_t Lumen_PortNextWakeMs(void);

/*
 * 定时关机倒计时（基于 RTC 1Hz 计数，息屏期间仍继续计时）：
 *   SetPeriod  : 设置周期（秒）并重新开始倒计时（0 = 关闭）；
 *   Activity   : 任意按键操作时刷新倒计时；
 *   Remaining  : 查询剩余秒数（供设置项显示倒计时）；
 *   TakeExpired: 读取并清除到期标志（由 UITask/Lumen_Tick 消费后执行关机）。
 * 以上接口均为短临界区操作，可在任务上下文调用。
 */
void Lumen_TimerOff_SetPeriod(uint32_t seconds);
void Lumen_TimerOff_Activity(void);
uint32_t Lumen_TimerOff_RemainingSec(void);
bool Lumen_TimerOff_TakeExpired(void);

/*
 * 任务上下文投递系统事件/按键提示位掩码（SYS_STATE_EVT_*，定义见 sys_state_app.h）
 * 到 sys_evt_queue 并唤醒 UI 任务：由 Lumen_Tick 统一消费、弹窗并驱动灯效。
 * 队列满时丢弃最旧一条后重发，保证最新提示生效。
 */
void Lumen_PostSystemHint(uint32_t evt_mask);

#ifdef __cplusplus
}
#endif

#endif /* LUMEN_PORT_H */
