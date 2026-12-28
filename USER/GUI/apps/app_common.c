#include <stdio.h>

#include "apps.h"
#include "lm_fonts.h"
#include "lm_widgets.h"
#include "music_manager.h"
#include "audio_source_app.h"
#include "log.h"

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
};

/* time on the left, radios + battery on the right; 10 px tall */
void app_status_bar(lm_ui_t *ui, lm_gfx_t *g, float y)
{
    lm_datetime_t now;
    lm_now(ui, &now);
    char t[8];
    snprintf(t, sizeof(t), "%02d:%02d", now.hour, now.min);
    lm_font(g, LM_FONT_TINY);
    lm_text(g, 8, y + 3, t);
    float x = LM_W - 8 - 18;
    lm_draw_battery(g, x, y + 3, 0.72f);
    x -= 16;
    lm_draw_usb(g, x, y + 8, lm_setting(ui, S_USB) != 0);
}

/* 设置项 -> MusicManager 同步：设置菜单/弹窗修改后立即生效 */
static void app_setting_changed(void *ctx, int id, int32_t old_v, int32_t new_v)
{
    (void)ctx;
    audio_log_printf("[UI] setting id=%d %ld->%ld\r\n", id, (long)old_v, (long)new_v);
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
}

void app_init_hooks(lm_ui_t *ui)
{
    MusicMgr_Init();
    lm_subscribe(&ui->settings, app_setting_changed, NULL);
    MusicMgr_SetMode((uint8_t)lm_setting(ui, S_PLAY_MODE));
    MusicMgr_SetVolume((uint8_t)lm_setting(ui, S_VOLUME));
    /* 默认内部 MP3 软解通道已由 DAC_App_Init 配置；仅当设置为蓝牙输入时切换 */
    if (lm_setting(ui, S_AUDIO_SRC) != 0)
    {
        (void)AudioSource_Set((uint8_t)AUDIO_SRC_BT);
    }
}
