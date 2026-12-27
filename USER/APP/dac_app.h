#ifndef __DAC_APP_H__
#define __DAC_APP_H__

/*
 * ES9018K2M DAC 应用封装（USER/APP 层）。
 * 依赖：I2C1 总线（sensors_app.c 中的 i2c_bus_1）、ES9018K2M 寄存器/应用驱动。
 * 仅由 AudioTask / 初始化任务在任务上下文调用，禁止在中断中调用。
 */

#include <stdint.h>
#include <stdbool.h>

int DAC_App_Init(void);
void DAC_App_SetVolume(uint8_t volume);        /* 0~100，软件渐变由 DAC_App_Process 推进 */
uint8_t DAC_App_GetVolume(void);
void DAC_App_SetMute(bool mute);
void DAC_App_Process(void);                    /* 周期调用，执行音量渐变 */
bool DAC_App_IsReady(void);
int DAC_App_Suspend(void);                     /* 关闭输出（进入低功耗/停止时可选） */
int DAC_App_Resume(void);

#endif /* __DAC_APP_H__ */
