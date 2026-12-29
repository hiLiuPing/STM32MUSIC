#ifndef __LED_APP_H__
#define __LED_APP_H__


#include "rgb_led.h"

typedef enum {
    LED_EVT_NONE = 0,
    LED_EVT_ON,
    LED_EVT_STATIC_RED,
    LED_EVT_STATIC_GREEN,
    LED_EVT_STATIC_BLUE,
    LED_EVT_BLINK_RED,
    LED_EVT_BLINK_GREEN,
    LED_EVT_BLINK_BLUE,
    LED_EVT_HEARTBEAT_RED,
    LED_EVT_HEARTBEAT_GREEN,
    LED_EVT_HEARTBEAT_BLUE,
    LED_EVT_BREATH_RED,
    LED_EVT_BREATH_GREEN,
    LED_EVT_BREATH_BLUE,
    /* 状态驱动新增灯效：快闪（周期 200ms）、慢闪（周期 1000ms，1 秒一次） */
    LED_EVT_BLINK_RED_FAST,
    LED_EVT_BLINK_GREEN_FAST,
    LED_EVT_BLINK_BLUE_SLOW,
    LED_EVT_RAINBOW,
    LED_EVT_STOP,
} LED_EVT_t;

/* F407: TIM2_CH2(PA1)=R, TIM2_CH3(PA2)=G, TIM2_CH4(PA3)=B */
extern LED_Object_t led_blue;
extern LED_Object_t led_green;
extern LED_Object_t led_red;

extern RGB_Object_t rgb;

/* 初始化三路 LED PWM 与 RGB 效果引擎（调度器启动前或任务中调用）。 */
void LED_App_Init(void);

/* 周期刷新 LED 效果（建议 10ms 调用一次）。 */
void LED_App_Update(void);

/* 开机闪灯提示：红/绿/蓝依次快闪，需在 FreeRTOS 调度器启动后调用。 */
void LED_App_BootBlink(void);

void LED_CMD_OnEvent(LED_EVT_t event);

#endif /* __LED_APP_H__ */
