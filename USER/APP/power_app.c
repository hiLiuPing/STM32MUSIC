#include "power_app.h"

#include "main.h"
#include "log.h"
#include "dac_app.h"
#include "music_manager.h"

static void (*s_pre_off_hook)(void);

void Power_App_SetPreOffHook(void (*hook)(void))
{
    s_pre_off_hook = hook;
}

/*
 * 系统关机（USER/APP 层）。
 * 顺序：先停播放队列、耳放静音，再执行关机前回调（移植层在此把有变化的应用配置
 * 写入内部 Flash 末尾扇区，通常仅几毫秒），最后拉高 PD1(ARM_RST) 切断供电。
 * 可在 UI 回调中调用。
 */
void Power_App_Off(void)
{
    MusicMgr_Stop();
    (void)DAC_App_Suspend();
    if (s_pre_off_hook != NULL)
    {
        s_pre_off_hook();
    }
    log_printf("[PWR] power off\r\n");
    HAL_GPIO_WritePin(ARM_RST_GPIO_Port, ARM_RST_Pin, GPIO_PIN_SET);
}
