#include "music_app.h"

#include <stdio.h>

#include "log.h"
#include "music_fft_app.h"
#include "power_app.h"
#include "user_MusicTask.h"

/* 蓝牙模块音量键靠长按触发；单次长按只需略超过模块长按门限，
 * 按住过久模块会连续升/降音量，导致一次长按音量跳变过快。 */
#define MUSIC_VOLUME_HOLD_MS 1200U

Music_Ble_State_t g_music_ble_state = {0};

/*
 * 音乐控制抽象层。
 * 这一层把“抽象命令”翻译成实体按键 GPIO 脉冲，方便替换真正的蓝牙音箱模块。
 * 本工程（F407）的蓝牙模块电源/音频通道由 SYS_CTRL / DAC_CHOOSE 控制：
 *   - 音源切换到蓝牙由 audio_source_app.c 调用 DAC_App_SetSource(true) 完成；
 *   - DOWN/UP/PLAY (PE2/PE5/PE3) 为模拟蓝牙模块按键输入（高脉冲有效）。
 * 注意：Music_* 动作含按键脉冲延时，只能由 MusicTask 在任务上下文调用。
 */

extern QueueHandle_t music_cmd_queue;

const KeyGpioTypeDef key_gpio[KEY_NUM] = {

    {DOWN_GPIO_Port, DOWN_Pin},
    {UP_GPIO_Port, UP_Pin},
    {PLAY_GPIO_Port, PLAY_Pin},

};

/**
 * @brief  向音乐任务发送控制命令
 * @param  cmd: 抽象控制命令
 * @retval None
 */
void music_send_cmd(MusicCtrlCmd cmd)
{
    MusicCtrlCmd stale_cmd;

    /* 音量命令执行时会产生约 1.2s 的模拟长按脉冲；若上一次音量脉冲还没结束
     * 又来了新的音量命令，直接丢弃，避免队列堆积后连续调节导致音量跳变。 */
    if (((cmd == CMD_VOL_UP) || (cmd == CMD_VOL_DOWN)) && (MusicTask_IsBusy() != 0U))
    {
        log_printf("[MusicCmdQ] drop busy vol cmd=%d\r\n", (int)cmd);
        return;
    }

    if (music_cmd_queue != NULL)
    {
        if (xQueueSend(music_cmd_queue, &cmd, 0) == pdPASS)
        {
            return;
        }

        (void)xQueueReceive(music_cmd_queue, &stale_cmd, 0);
        if (xQueueSend(music_cmd_queue, &cmd, 0) != pdPASS)
        {
            log_printf("[MusicCmdQ] drop cmd=%d\r\n", (int)cmd);
        }
    }
}

/**
 * @brief  模拟一次短按
 * @param  key: 目标按键
 * @retval None
 */
void SimKey_Click(KeyIndexTypeDef key)
{
    if (key >= KEY_NUM)
    {
        return;
    }

    HAL_GPIO_WritePin(key_gpio[key].port, key_gpio[key].pin, GPIO_PIN_SET);
    vTaskDelay(pdMS_TO_TICKS(100));
    HAL_GPIO_WritePin(key_gpio[key].port, key_gpio[key].pin, GPIO_PIN_RESET);
    vTaskDelay(pdMS_TO_TICKS(50));
}

/**
 * @brief  模拟一次双击
 * @param  key: 目标按键
 * @retval None
 */
void SimKey_DoubleClick(KeyIndexTypeDef key)
{
    SimKey_Click(key);
    vTaskDelay(pdMS_TO_TICKS(100));
    SimKey_Click(key);
}

/**
 * @brief  模拟长按
 * @param  key: 目标按键
 * @param  sec: 按下时长，单位秒
 * @retval None
 */
void SimKey_LongPress(KeyIndexTypeDef key, uint32_t sec)
{
    if (key >= KEY_NUM)
    {
        return;
    }

    // uint32_t ms = (uint32_t)(sec * 1000.0f);

    HAL_GPIO_WritePin(key_gpio[key].port, key_gpio[key].pin, GPIO_PIN_SET);
    vTaskDelay(pdMS_TO_TICKS(sec));
    HAL_GPIO_WritePin(key_gpio[key].port, key_gpio[key].pin, GPIO_PIN_RESET);
    vTaskDelay(pdMS_TO_TICKS(100));
}

/**
 * @brief  上一曲
 */
void Music_Up(void)
{
    log_printf("Music_Up\r\n");
    SimKey_Click(KEY2);
}

/**
 * @brief  播放/暂停切换
 */
void Music_Play_Stop(void)
{
    log_printf("Music_Play_Stop\r\n");
    SimKey_Click(KEY3);
}

/**
 * @brief  下一曲
 */
void Music_Next(void)
{
    log_printf("Music_Next\r\n");
    SimKey_Click(KEY1);
}

/**
 * @brief  进入蓝牙配对模式
 */
void Music_Pair(void)
{
    log_printf("Music_Pair\r\n");
    SimKey_LongPress(KEY3, 3000);
}

/**
 * @brief  清除蓝牙配对记录
 */
void Music_ClearPair(void)
{
    log_printf("Music_ClearPair\r\n");
    SimKey_LongPress(KEY3, 5000);
}

/**
 * @brief  打开蓝牙模块电源
 * @note   本工程蓝牙模块由 SYS_CTRL 控制；音频通道切换仍由 AudioSource_Set()
 *         统一处理（DAC_App_SetSource）。
 */
void Music_PowerOn(void)
{
    log_printf("Music_PowerOn\r\n");
    HAL_GPIO_WritePin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin, GPIO_PIN_SET);
    g_music_ble_state.music_ble_power = 1U;
}

/**
 * @brief  关闭蓝牙模块电源
 */
void Music_PowerOff(void)
{
    log_printf("Music_PowerOff\r\n");
    MusicFFT_BtStop();
    g_music_ble_state.music_played = 0U;
    g_music_ble_state.ble_connected = 0U;
    HAL_GPIO_WritePin(SYS_CTRL_GPIO_Port, SYS_CTRL_Pin, GPIO_PIN_RESET);
    g_music_ble_state.music_ble_power = 0U;
}

/**
 * @brief  音量加
 */
void Music_VolumeUp(void)
{
    log_printf("Music_VolumeUp\r\n");
    SimKey_LongPress(KEY1, MUSIC_VOLUME_HOLD_MS);
}

/**
 * @brief  音量减
 */
void Music_VolumeDown(void)
{
    log_printf("Music_VolumeDown\r\n");
    SimKey_LongPress(KEY2, MUSIC_VOLUME_HOLD_MS);
}

/**
 * @brief  系统断电
 */
void System_PowerOff(void)
{
    log_printf("System_PowerOff\r\n");
    Power_App_Off();
}
