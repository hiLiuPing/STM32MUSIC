#ifndef LUMEN_PORT_H
#define LUMEN_PORT_H

/*
 * LUMEN 移植层（STM32F407 + FreeRTOS + HAL F4）。
 * 负责：ST7305 单色屏（SPI1, 384x168）初始化与刷屏、按键采样、RTC 时间、
 *       设置项存取占位，以及 LUMEN 的初始化和每帧驱动。
 */

#include <stdint.h>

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

/* 执行一帧：读按键 -> 更新动画/页面 -> 刷屏（建议 10ms 周期）。 */
void Lumen_Tick(void);

/* 独立 UI 任务入口：初始化失败时每秒重试，成功后循环 Lumen_Tick。 */
void Lumen_Task(void *argument);

/* 阻塞运行 LUMEN 主循环（Lumen_Task 的兼容接口，同样不返回）。 */
void lumen_run(void);

#ifdef __cplusplus
}
#endif

#endif /* LUMEN_PORT_H */
