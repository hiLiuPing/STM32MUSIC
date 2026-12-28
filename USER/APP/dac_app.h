#ifndef __DAC_APP_H__
#define __DAC_APP_H__

/*
 * 音频输出应用封装（USER/APP 层）。
 * 硬件：ES9018K2M（DAC 保持上电默认 0dB，不做 I2C 配置）+ 耳放使能 HPEN。
 * 静音用 HPEN 引脚，音量用软件数字增益，均由 AudioTask / 初始化任务在任务上下文调用。
 */

#include <stdint.h>
#include <stdbool.h>

int DAC_App_Init(void);                        /* 选择 MP3 软解通道并设置 HPEN/DAC 引脚电平 */
int DAC_App_SetSource(bool bluetooth);         /* 切换音源通道：false=MP3 软解(静音)，true=蓝牙(出声) */
void DAC_App_SetVolume(uint8_t volume);        /* 0~100，软件数字增益，解码时即时生效 */
uint8_t DAC_App_GetVolume(void);
int DAC_App_SetMute(bool mute);                /* HPEN：true=静音(拉低)，0 成功；负值=引脚未就绪；蓝牙通道下忽略静音请求 */
void DAC_App_LogPins(void);                    /* 打印 SYS_CTRL/DAC_CHOOSE/DAC_EN/DAC_RST/HPEN 实际电平 */
void DAC_App_Process(void);                    /* 保留接口，当前为空实现 */
bool DAC_App_IsReady(void);
int DAC_App_Suspend(void);                     /* 耳放静音 */
int DAC_App_Resume(void);

#endif /* __DAC_APP_H__ */
