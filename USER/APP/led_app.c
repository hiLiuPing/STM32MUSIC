#include "led_app.h"
#include "tim.h"
#include "FreeRTOS.h"
#include "task.h"

/* 闪烁周期：200ms = 100ms 亮 / 100ms 灭（快闪）；1000ms = 1 秒闪一次（慢闪） */
#define LED_BLINK_FAST_MS   200U
#define LED_BLINK_SLOW_MS   1000U

/* F407: TIM2_CH2(PA1)=R, TIM2_CH3(PA2)=G, TIM2_CH4(PA3)=B */
LED_Object_t led_blue;
LED_Object_t led_green;
LED_Object_t led_red;

RGB_Object_t rgb;

void LED_App_Init(void)
{
    LED_Driver_Init(&led_red,   LED_R_GPIO_Port, LED_R_Pin, &htim2, TIM_CHANNEL_2, 1U);
    LED_Driver_Init(&led_green, LED_G_GPIO_Port, LED_G_Pin, &htim2, TIM_CHANNEL_3, 1U);
    LED_Driver_Init(&led_blue,  LED_B_GPIO_Port, LED_B_Pin, &htim2, TIM_CHANNEL_4, 1U);

    RGB_Init(&rgb, &led_red, &led_green, &led_blue);
}

void LED_App_Update(void)
{
    LED_Driver_Update();
    RGB_Update(&rgb, 10U);
}

/* 开机闪灯：红 → 绿 → 蓝各闪 3 次（周期 200ms，每路 600ms），结束后熄灭。
 * 需在调度器启动后调用（内部使用 vTaskDelay）。 */
void LED_App_BootBlink(void)
{
    static const uint32_t s_colors[] = {
        RGB_COLOR_RED,
        RGB_COLOR_GREEN,
        RGB_COLOR_BLUE,
    };

    for (uint32_t i = 0U; i < (sizeof(s_colors) / sizeof(s_colors[0])); i++)
    {
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, 200U, 600U, s_colors[i], 0U);

        for (uint32_t t = 0U; t < 60U; t++)
        {
            LED_App_Update();
            vTaskDelay(pdMS_TO_TICKS(10U));
        }

        RGB_Stop(&rgb);
        LED_App_Update();
    }
}

void LED_CMD_OnEvent(LED_EVT_t event)
{

    switch (event)
    {
    case LED_EVT_ON:
        RGB_SendCmd(&rgb, RGB_EFFECT_STATIC, 0, 0, RGB_COLOR_WHITE, 0);
        break;
  case LED_EVT_STATIC_RED:
        RGB_SendCmd(&rgb, RGB_EFFECT_STATIC, 0, 0, RGB_COLOR_RED, 0);
        break;
    case LED_EVT_STATIC_GREEN:
        RGB_SendCmd(&rgb, RGB_EFFECT_STATIC, 0, 0, RGB_COLOR_GREEN, 0);
        break;
    case LED_EVT_STATIC_BLUE:
        RGB_SendCmd(&rgb, RGB_EFFECT_STATIC, 0, 0, RGB_COLOR_BLUE, 0);
        break;
    case LED_EVT_BLINK_RED:
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, 1000, 0, RGB_COLOR_RED, 0);
        break;
    case LED_EVT_BLINK_GREEN:
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, 1000, 0, RGB_COLOR_GREEN, 0);
        break;
    case LED_EVT_BLINK_BLUE:
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, 1000, 0, RGB_COLOR_BLUE, 0);
        break;
    case LED_EVT_HEARTBEAT_RED:
        RGB_SendCmd(&rgb, RGB_EFFECT_HEARTBEAT, 2000, 2000, RGB_COLOR_RED, 0);
        break;
    case LED_EVT_HEARTBEAT_GREEN:

      RGB_SendCmd(&rgb, RGB_EFFECT_HEARTBEAT, 2000, 2000, RGB_COLOR_GREEN, 0);
        break;
    case LED_EVT_HEARTBEAT_BLUE:
        RGB_SendCmd(&rgb, RGB_EFFECT_HEARTBEAT, 2000, 2000, RGB_COLOR_BLUE, 0);
        break;
     case LED_EVT_BREATH_RED:
        RGB_SendCmd(&rgb, RGB_EFFECT_BREATH, 5000, 0, RGB_COLOR_RED, 0);
        break;
    case LED_EVT_BREATH_GREEN:
        RGB_SendCmd(&rgb, RGB_EFFECT_BREATH, 5000, 0, RGB_COLOR_GREEN, 0);
        break;
    case LED_EVT_BREATH_BLUE:
        RGB_SendCmd(&rgb, RGB_EFFECT_BREATH, 5000, 0, RGB_COLOR_BLUE, 0);
        break;
    case LED_EVT_BLINK_RED_FAST:
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, LED_BLINK_FAST_MS, 0, RGB_COLOR_RED, 0);
        break;
    case LED_EVT_BLINK_GREEN_FAST:
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, LED_BLINK_FAST_MS, 0, RGB_COLOR_GREEN, 0);
        break;
    case LED_EVT_BLINK_BLUE_SLOW:
        RGB_SendCmd(&rgb, RGB_EFFECT_BLINK, LED_BLINK_SLOW_MS, 0, RGB_COLOR_BLUE, 0);
        break;
    case LED_EVT_RAINBOW:
       RGB_SendCmd(&rgb, RGB_EFFECT_RAINBOW, 5000, 0, 0, 0);
        break;
    case LED_EVT_STOP:
        RGB_Stop(&rgb);
        break;

    default:
        break;
    }
}
