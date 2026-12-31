/*
 * 蓝牙自动关闭定时实现。
 * 并发约定：
 *   - s_active / s_remain / s_latched / s_expired 仅在 RTC 中断与任务临界区中读写；
 *   - 任务侧修改（SetTimeout/KeyActivity/TakeExpired/BtSourceEntered）用 taskENTER_CRITICAL 保护；
 *   - RTC 中断侧（1Hz）天然与任务互斥，只做短逻辑，不调用 FreeRTOS 阻塞接口。
 */
#include "bt_autooff_app.h"

#include "FreeRTOS.h"
#include "task.h"

#include "sys_state_app.h"

static volatile uint32_t s_timeout_sec = BT_AUTOOFF_DEFAULT_SEC;
static volatile uint32_t s_remain_sec;
static volatile bool     s_active;
static volatile bool     s_latched;      /* 已自动关闭一次，等待重新进入蓝牙/恢复播放后解除 */
static volatile bool     s_expired;      /* 到期待 UI 任务处理 */

static uint32_t bt_clamp(uint32_t sec)
{
    if (sec < BT_AUTOOFF_MIN_SEC)
    {
        sec = BT_AUTOOFF_MIN_SEC;
    }
    if (sec > BT_AUTOOFF_MAX_SEC)
    {
        sec = BT_AUTOOFF_MAX_SEC;
    }
    return sec;
}

void BtAutoOff_Init(uint32_t timeout_sec)
{
    taskENTER_CRITICAL();
    s_timeout_sec = bt_clamp(timeout_sec);
    s_remain_sec = 0U;
    s_active = false;
    s_latched = false;
    s_expired = false;
    taskEXIT_CRITICAL();
}

void BtAutoOff_SetTimeout(uint32_t timeout_sec)
{
    taskENTER_CRITICAL();
    s_timeout_sec = bt_clamp(timeout_sec);
    if (s_active)
    {
        s_remain_sec = s_timeout_sec;
    }
    taskEXIT_CRITICAL();
}

void BtAutoOff_BtSourceEntered(void)
{
    taskENTER_CRITICAL();
    s_active = false;
    s_remain_sec = 0U;
    s_latched = false;
    s_expired = false;
    taskEXIT_CRITICAL();
}

bool BtAutoOff_1HzIsr(uint8_t pins, bool bt_mode)
{
    bool music_on = (pins & SYS_PIN_BT_PLAY) != 0U;
    bool connect = (pins & SYS_PIN_BT_CONNECT) != 0U;

    if (!bt_mode)
    {
        /* 非蓝牙模式：蓝牙模块未使用，清空定时与锁存 */
        s_active = false;
        s_remain_sec = 0U;
        s_latched = false;
        return false;
    }

    if (music_on)
    {
        /* MUSIC_ON 为高（正在播放）：停止定时并解除自动关闭锁存 */
        s_active = false;
        s_remain_sec = 0U;
        s_latched = false;
        return false;
    }

    if (s_latched)
    {
        return false;
    }

    /* 蓝牙模式且 MUSIC_ON 低（或 CONNECT 低）：开启/继续倒计时 */
    if (!connect || !music_on)
    {
        if (!s_active)
        {
            s_active = true;
            s_remain_sec = s_timeout_sec;
        }
        if (s_remain_sec > 1U)
        {
            s_remain_sec--;
            return false;
        }
        s_remain_sec = 0U;
        s_active = false;
        s_latched = true;
        s_expired = true;
        return true;
    }
    return false;
}

void BtAutoOff_KeyActivity(void)
{
    taskENTER_CRITICAL();
    if (s_active)
    {
        s_remain_sec = s_timeout_sec;
    }
    taskEXIT_CRITICAL();
}

bool BtAutoOff_TakeExpired(void)
{
    bool expired;

    taskENTER_CRITICAL();
    expired = s_expired;
    s_expired = false;
    taskEXIT_CRITICAL();
    return expired;
}

uint32_t BtAutoOff_RemainingSec(void)
{
    uint32_t rem;

    taskENTER_CRITICAL();
    rem = s_active ? s_remain_sec : 0U;
    taskEXIT_CRITICAL();
    return rem;
}
