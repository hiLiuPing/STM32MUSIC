#include "audio_source_app.h"

#include "FreeRTOS.h"
#include "task.h"

#include "dac_app.h"
#include "bt_autooff_app.h"
#include "log.h"
#include "music_fft_app.h"
#include "music_manager.h"

static uint8_t s_source = (uint8_t)AUDIO_SRC_MP3;

uint8_t AudioSource_Get(void)
{
    return s_source;
}

bool AudioSource_IsBt(void)
{
    return (s_source == (uint8_t)AUDIO_SRC_BT);
}

int AudioSource_Set(uint8_t source)
{
    if (source != (uint8_t)AUDIO_SRC_BT)
    {
        source = (uint8_t)AUDIO_SRC_MP3;
    }
    if (source == s_source)
    {
        return 0;
    }

    if (source == (uint8_t)AUDIO_SRC_BT)
    {
        MusicState_t st;

        /* 1. 停止当前音乐播放：MusicMgr_Stop 递增会话并下发 AUDIO_CMD_STOP /
         *    STREAM_STOP，AudioTask 收到后停 I2S2 DMA、解码与存储读流。
         *    若正在播放/缓冲，稍等 AudioTask 处理完停止命令再切换 DAC 通道，
         *    确保先停 MP3 再打开蓝牙通道与 I2S3 频谱接收。 */
        MusicMgr_GetState(&st);
        MusicMgr_Stop();
        if (st.playing || st.buffering)
        {
            vTaskDelay(pdMS_TO_TICKS(30U));
        }

        /* 2. 切换 DAC 通道到外部蓝牙并打开蓝牙模块与耳放：
         *    SYS_CTRL=1, DAC_CHOOSE=1, DAC_EN=0, DAC_RST=1, HPEN=1。
         *    切到蓝牙后 DAC_App_SetMute() 会被忽略，避免 AudioTask 处理
         *    STOP 时把 HPEN 拉低导致蓝牙无声。 */
        DAC_App_SetSource(true);

        /* 3. 蓝牙模块 I2S 输出同时接入 MCU I2S3，启动接收用于频谱显示 */
        if (MusicFFT_BtStart(MUSIC_FFT_BT_DEFAULT_RATE) != 0)
        {
            log_printf("[SRC] bt fft start failed\r\n");
        }

        s_source = (uint8_t)AUDIO_SRC_BT;
        BtAutoOff_BtSourceEntered();    /* 重新进入蓝牙模式：解除自动关闭锁存并重新监测 */
        log_printf("[SRC] -> BT external input\r\n");
    }
    else
    {
        /* 切回内部 MP3 软解：停蓝牙频谱接收 -> 关蓝牙模块、选回 MP3 通道、静音耳放 */
        MusicFFT_BtStop();
        DAC_App_SetSource(false);
        s_source = (uint8_t)AUDIO_SRC_MP3;
        log_printf("[SRC] -> MP3 soft decode\r\n");
    }

    return 0;
}
