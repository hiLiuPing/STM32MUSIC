/* Private includes -----------------------------------------------------------*/
#include "tim.h"
#include "usart.h"
#include "main.h"
#include "i2c.h"
#include "user_TasksInit.h"

#include "key.h"
#include "log.h"
#include "led_app.h"
#include "i2c_bus.h"
#include "data_app.h"
#include "sensors_app.h"
#include "sd_nand_app.h"
#include "usb_msc_app.h"
#include "dac_app.h"
#include "music_fft_app.h"

static void Hardware_LogDacPowerPins(void)
{
    log_printf("[DAC_PWR] CHOOSE=%u SYS_CTRL=%u DAC_EN=%u RESET=%u HPEN=%u\r\n",
               (unsigned)HAL_GPIO_ReadPin(DAC_CHOOSE_GPIO_Port, DAC_CHOOSE_Pin),
               (unsigned)HAL_GPIO_ReadPin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin),
               (unsigned)HAL_GPIO_ReadPin(DAC_EN_GPIO_Port, DAC_EN_Pin),
               (unsigned)HAL_GPIO_ReadPin(DAC_RST_GPIO_Port, DAC_RST_Pin),
               (unsigned)HAL_GPIO_ReadPin(HPEN_GPIO_Port, HPEN_Pin));
}


/**
 * @brief  硬件初始化任务
 * @note   系统上电后的入口任务，顺序：日志 -> LED -> 按键。
 *         全部完成后置位 g_system_hw_ready，其它任务开始运行。
 * @param  argument: 未使用
 * @retval None
 */
void HardwareInitTask(void *argument)
{
    (void)argument;

    /* 日志使用 USART1（PA9/PA10，115200）。 */
    log_init(&huart1);
    log_printf("[BOOT] sysclk=%lu heap=%lu\r\n",
               (unsigned long)SystemCoreClock,
               (unsigned long)xPortGetFreeHeapSize());

    /* RGB LED：TIM2_CH2(PA1)=R, TIM2_CH3(PA2)=G, TIM2_CH4(PA3)=B */
    LED_App_Init();
    log_printf("[INIT] led ok\r\n");

    /* 按键：SW(PA0) / KEY_LEFT(PC0) / KEY_OK(PC1) / KEY_RIGHT(PC2) */
    Key_Init();
    log_printf("[INIT] key ok\r\n");

    /* I2C 总线：当前 F407 仅配置 I2C1（PB6/PB7），传感器与 EEPROM 共用。 */
    I2C_Bus_Init(&i2c_bus_1);
    log_printf("[INIT] i2c1 bus object ok (I2C1/PB6/PB7, 100kHz)\r\n");
    /* 数据中枢与传感器：初始化 EEPROM 配置存储、LIS3DH/SHT40/MAX17048。 */
    DataApp_Init();
    Time_Init();
    APP_Sensors_Init();
    log_printf("[INIT] sensors ok\r\n");

    /* SD NAND（SDIO）：初始化 -> 容量/块读 -> FatFs 挂载 -> 读写自测。 */
    (void)SD_App_Init();
    log_printf("[INIT] sd nand app done\r\n");

    /* USB MSC 服务：创建工作队列与设备断开状态，U 盘模式由设置里的开关控制。 */
    if (USB_MSC_App_Init() != 0)
    {
        log_printf("[INIT] usb msc init failed\r\n");
    }
    else
    {
        log_printf("[INIT] usb msc service ready\r\n");
    }


HAL_GPIO_WritePin(GPIOE, DAC_CHOOSE_Pin, GPIO_PIN_RESET);
HAL_Delay(10);
HAL_GPIO_WritePin(GPIOE, SYS_CTRL_Pin, GPIO_PIN_RESET);
HAL_GPIO_WritePin(GPIOE, DAC_EN_Pin, GPIO_PIN_RESET);
HAL_Delay(10);
    /* RESETB 低电平有效：先拉低产生一次可靠硬复位，再释放；HPEN 先保持低（耳放静音，
     * 等 AudioTask 启动 I2S DMA 后再由 DAC_App_SetMute(false) 拉高） */
    HAL_GPIO_WritePin(GPIOD, DAC_RST_Pin, GPIO_PIN_RESET);
    HAL_Delay(10);
    HAL_GPIO_WritePin(GPIOD, DAC_RST_Pin, GPIO_PIN_SET);
    HAL_Delay(20);
    HAL_GPIO_WritePin(GPIOD, HPEN_Pin, GPIO_PIN_RESET);

    /* 音频通道与 DAC/耳放引脚（SYS_CTRL=0 关蓝牙, DAC_CHOOSE=0 选 MP3, DAC_EN=0 输出开,
     * DAC_RST=1, HPEN=0 静音）。DAC 不上电重新配置，保持默认最大音量，音量由软件增益控制 */
    if (DAC_App_Init() != 0)
    {
        log_printf("[INIT] dac app init failed\r\n");
    }
    else
    {
        log_printf("[INIT] dac app ok\r\n");
    }

    /* FFT 频谱：初始化 256 点实数 FFT 与 Hann 窗（纯内存，不访问外设） */
    MusicFFT_Init();

    User_Tasks_SetHardwareReady();
    /* 该任务随后自删除，先记录其栈历史最低水位（单位：字） */
    log_printf("[MEM] hwinit stack_high_water=%lu words\r\n",
               (unsigned long)uxTaskGetStackHighWaterMark(NULL));
    vTaskDelete(NULL);
}
