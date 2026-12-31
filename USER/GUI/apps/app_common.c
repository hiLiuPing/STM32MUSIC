#include <stdio.h>

#include "apps.h"
#include "app_i18n.h"
#include "font_ext.h"
#include "lm_fonts.h"
#include "lm_widgets.h"
#include "music_manager.h"
#include "audio_eq_app.h"
#include "audio_source_app.h"
#include "bt_autooff_app.h"
#include "lumen_port.h"
#include "sensors_app.h"
#include "sys_state_app.h"
#include "settings_store_app.h"
#include "log.h"

/* 充电中的电池图标：4 格电量按 250ms 逐格点亮循环（固定外框 + 逐个填充格）。 */
static void app_battery_charging(lm_gfx_t *g, float x, float y, uint32_t ms)
{
    uint32_t lit = 1U + ((ms / 250U) % 4U);
    uint32_t i;

    lm_frame(g, x, y, 18, 10);
    lm_box(g, x + 18.f, y + 3.f, 2.f, 4.f);
    for (i = 0U; i < lit; i++)
    {
        lm_box(g, x + 2.f + (float)i * 3.5f, y + 2.f, 3.f, 6.f);
    }
}

const int32_t app_defaults[S_COUNT] = {
    [LM_S_BRIGHTNESS] = 80,
    [LM_S_INVERT]     = 0,
    [LM_S_AUTOSLEEP]  = 30,
    [LM_S_MOTION]     = 100,
    [LM_S_VIBRATE]    = 0,
    [S_USB]           = 0,
    [S_PLAY_MODE]     = 0,
    [S_VOLUME]        = 20,
    [S_AUDIO_SRC]     = 0,      /* 0=内部 MP3 软解，1=外部蓝牙输入 */
    [S_TIMER_OFF]     = 2,      /* 定时关机：1~5 小时，默认 2 小时 */
    [S_BT_AUTO_OFF]   = 180,    /* 蓝牙自动关闭：30~600 秒，默认 180 秒 */
    [S_LANGUAGE]      = 0,      /* 菜单语言：0=English，1=中文 */
    [S_EQ_PRESET]     = AUDIO_EQ_OFF,
    [S_EQ_BAND0]      = 0,      /* 自定义 EQ 10 段默认平直（其余段由数组默认 0 初始化） */
};

/* 顶部状态条：左侧依次 时间(HH:MM) → 温度 → 电池（图标+百分比）；USB 图标仅 U 盘模式开启时显示；TINY 字体 */
void app_status_bar(lm_ui_t *ui, lm_gfx_t *g, float y)
{
    lm_datetime_t now;
    sensor_snapshot_t env;
    char buf[24];
    float x = 8.f;

    Sensors_GetSnapshot(&env);
    lm_now(ui, &now);
    lm_font(g, LM_FONT_TINY);
    snprintf(buf, sizeof(buf), "%02d:%02d", now.hour, now.min);
    x = (float)lm_text(g, x, y + 3.f, buf) + 7.f;

    /* 温度：SHT40，一位小数 + °C（° 为外置字库 0x00B0 字形） */
    {
        float t = env.temp;
        int ti = (int)(t * 10.f + ((t >= 0.f) ? 0.5f : -0.5f));
        int ta = (ti < 0) ? -ti : ti;
        snprintf(buf, sizeof(buf), "%s%d.%d\xC2\xB0" "C",
                 (ti < 0) ? "-" : "", ta / 10, ta % 10);
        x = (float)lm_text(g, x, y + 3.f, buf) + 8.f;
    }

    /* 电池：图标（充电动画 / 低电量闪烁 / 普通电量条） + 百分比 */
    {
        float soc = env.soc;
        sys_state_t st;

        if (soc < 0.f) soc = 0.f;
        if (soc > 100.f) soc = 100.f;
        SysState_Get(&st);
        if (st.battery.charging)
        {
            app_battery_charging(g, x, y + 3.f, ui->ms);
        }
        else if (st.battery.low)
        {
            /* 低电量：电池图标按 500ms 亮/灭闪烁（外框与电量条一起闪烁） */
            if (((ui->ms / 500U) & 1U) == 0U)
            {
                lm_draw_battery(g, x, y + 3.f, soc / 100.f);
            }
        }
        else
        {
            lm_draw_battery(g, x, y + 3.f, soc / 100.f);
        }
        x += 23.f;
        snprintf(buf, sizeof(buf), "%d%%", (int)(soc + 0.5f));
        lm_text(g, x, y + 3.f, buf);
    }

    /* 右上角 USB 图标：仅当 U 盘模式真正开启时显示，平时不占位置（原常驻图标已去掉） */
    if (lm_setting(ui, S_USB) != 0)
    {
        lm_draw_usb(g, (float)LM_W - 18.f, y + 8.f, true);
    }
}

/* 设置项 -> MusicManager 同步：设置菜单/弹窗修改后立即生效 */
static void app_setting_changed(void *ctx, int id, int32_t old_v, int32_t new_v)
{
    lm_ui_t *ui = (lm_ui_t *)ctx;

    audio_log_printf("[UI] setting id=%d %ld->%ld\r\n", id, (long)old_v, (long)new_v);
    /* 延迟 3s 写入内部 Flash（由 AppDataTask 周期执行 SettingsStore_Service 落盘） */
    if (ui != NULL)
    {
        SettingsStore_RequestSave(ui->settings.v, S_COUNT);
    }
    if (id == S_PLAY_MODE)
    {
        MusicMgr_SetMode((uint8_t)new_v);
    }
    else if (id == S_VOLUME)
    {
        MusicMgr_SetVolume((uint8_t)new_v);
    }
    else if (id == S_AUDIO_SRC)
    {
        (void)AudioSource_Set((uint8_t)(new_v != 0 ? AUDIO_SRC_BT : AUDIO_SRC_MP3));
    }
    else if (id == S_TIMER_OFF)
    {
        int32_t h = new_v;
        if (h < 1) h = 1;
        if (h > 5) h = 5;
        Lumen_TimerOff_SetPeriod((uint32_t)h * 3600U);
    }
    else if (id == S_BT_AUTO_OFF)
    {
        int32_t s = new_v;
        if (s < (int32_t)BT_AUTOOFF_MIN_SEC) s = (int32_t)BT_AUTOOFF_MIN_SEC;
        if (s > (int32_t)BT_AUTOOFF_MAX_SEC) s = (int32_t)BT_AUTOOFF_MAX_SEC;
        BtAutoOff_SetTimeout((uint32_t)s);
    }
    else if (id == S_LANGUAGE)
    {
        /* 切换菜单语言：文本层所有 lm_text/lm_text_w 即时按新语言翻译 */
        app_i18n_set_lang((int)new_v);
        {
            lm_ui_t *ui = Lumen_GetUi();
            if (ui != NULL)
            {
                ui->force_full = true;
            }
        }
    }
    else if (id == S_EQ_PRESET)
    {
        AudioEQ_SetPreset((uint8_t)new_v);
    }
    else if ((id >= S_EQ_BAND0) && (id <= S_EQ_BAND9))
    {
        AudioEQ_SetCustomGain((uint8_t)(id - S_EQ_BAND0), (int8_t)new_v);
    }
}

void app_init_hooks(lm_ui_t *ui)
{
    /* 安装外置中文点阵字形提供者与中英文翻译钩子（须在首帧渲染前） */
    FontExt_Init();
    lm_gfx_set_translator(app_i18n);
    app_i18n_set_lang((int)lm_setting(ui, S_LANGUAGE));

    MusicMgr_Init();

    /* 均衡器：按掉电保存的设置恢复预设与自定义 10 段增益 */
    AudioEQ_Init();
    AudioEQ_SetPreset((uint8_t)lm_setting(ui, S_EQ_PRESET));
    {
        uint8_t b;
        for (b = 0U; b < AUDIO_EQ_BANDS; b++)
        {
            AudioEQ_SetCustomGain(b, (int8_t)lm_setting(ui, S_EQ_BAND0 + (int)b));
        }
    }

    lm_subscribe(&ui->settings, app_setting_changed, ui);
    /* 自动息屏上限 600 秒（0 = 不息屏）：兼容旧配置/异常存储值，统一钳制 */
    {
        int32_t sleep_s = lm_setting(ui, LM_S_AUTOSLEEP);
        if (sleep_s < 0)
        {
            lm_setting_set(ui, LM_S_AUTOSLEEP, 0);
        }
        else if (sleep_s > 600)
        {
            lm_setting_set(ui, LM_S_AUTOSLEEP, 600);
        }
    }
    MusicMgr_SetMode((uint8_t)lm_setting(ui, S_PLAY_MODE));
    MusicMgr_SetVolume((uint8_t)lm_setting(ui, S_VOLUME));
    /* 默认内部 MP3 软解通道已由 DAC_App_Init 配置；仅当设置为蓝牙输入时切换 */
    if (lm_setting(ui, S_AUDIO_SRC) != 0)
    {
        (void)AudioSource_Set((uint8_t)AUDIO_SRC_BT);
    }
    /* 启动定时关机倒计时：无按键操作达到设定小时数后自动关机，任意按键刷新 */
    {
        int32_t h = lm_setting(ui, S_TIMER_OFF);
        if (h < 1) h = 1;
        if (h > 5) h = 5;
        Lumen_TimerOff_SetPeriod((uint32_t)h * 3600U);
    }
    /* 蓝牙自动关闭定时初始化（RTC 1Hz 中断驱动，先于 s_ready 置位） */
    {
        int32_t s = lm_setting(ui, S_BT_AUTO_OFF);
        if (s < (int32_t)BT_AUTOOFF_MIN_SEC) s = (int32_t)BT_AUTOOFF_MIN_SEC;
        if (s > (int32_t)BT_AUTOOFF_MAX_SEC) s = (int32_t)BT_AUTOOFF_MAX_SEC;
        BtAutoOff_Init((uint32_t)s);
    }
}
