#ifndef __LOW_POWER_BSP_H__
#define __LOW_POWER_BSP_H__

/*
 * 低功耗 BSP（STM32F407 STOP 模式）：
 *   - Begin：保存并关闭除唤醒源外的全部 NVIC 中断、关闭 SysTick 中断时钟，
 *            将 PC0/PC1/PC2（KEY_LEFT/OK/RIGHT）配置为下降沿 EXTI 唤醒；
 *   - Wait ：清唤醒标志后进入 STOP（WFI），RTC 唤醒中断（STOP 期间约 25Hz）或按键 EXTI 唤醒后返回。
 *            返回时系统时钟为 HSI，由 End 统一恢复到 168MHz PLL；
 *   - End  ：恢复 168MHz 主时钟（HSE+PLL）、恢复 NVIC/SysTick、还原按键 GPIO 为输入。
 *
 * 说明：SW(PA0) 与 KEY_LEFT(PC0) 共用 EXTI0 线，无法同时配置为边沿中断，
 *       因此本模块用 EXTI0/1/2 中断唤醒 LEFT/OK/RIGHT，SW 由 RTC 唤醒中断轮询兜底
 *       （STOP 期间约 25Hz，LowPower_BspStopAnyKeyPressed）。
 */

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>

/* 开始 STOP 准备：关闭非唤醒中断、配置按键 EXTI（仅任务上下文调用）。 */
void LowPower_BspStopBegin(void);

/* 进入一次 STOP 并等待唤醒（RTC/按键 EXTI），返回时处于 HSI 时钟。 */
void LowPower_BspStopWait(void);

/* 结束 STOP：恢复系统时钟/中断/按键 GPIO（仅任务上下文调用）。 */
void LowPower_BspStopEnd(void);

/* 本次 STOP 期间是否已有按键 EXTI 唤醒（读取后不清除，End 时统一复位）。 */
bool LowPower_BspStopKeyWakePending(void);

/* 读取四路按键是否有任意一个处于按下电平（低有效），供 RTC 中断轮询兜底。 */
bool LowPower_BspStopAnyKeyPressed(void);

#ifdef __cplusplus
}
#endif

#endif /* __LOW_POWER_BSP_H__ */
