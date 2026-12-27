#ifndef __POWER_APP_H__
#define __POWER_APP_H__

/*
 * 系统电源管理（USER/APP 层）。
 * 关机电平沿用旧 System_PowerOff 约定：PD1(ARM_RST) 拉高切断系统供电。
 */

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 立即执行关机序列：停止播放、耳放静音，然后拉高 ARM_RST 断电。 */
void Power_App_Off(void);

#ifdef __cplusplus
}
#endif

#endif /* __POWER_APP_H__ */
