#include "power_app.h"

#include "main.h"
#include "log.h"
#include "dac_app.h"
#include "music_manager.h"

/*
 * 系统关机（USER/APP 层）。
 * 顺序：先停播放队列、耳放静音，再拉高 PD1(ARM_RST) 切断供电；
 * 全部为立即返回操作，可在 UI 回调中调用。
 */
void Power_App_Off(void)
{
    log_printf("[PWR] power off\r\n");
    MusicMgr_Stop();
    (void)DAC_App_Suspend();
    HAL_GPIO_WritePin(ARM_RST_GPIO_Port, ARM_RST_Pin, GPIO_PIN_SET);
}
