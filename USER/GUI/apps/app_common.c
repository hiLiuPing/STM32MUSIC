#include <stdio.h>

#include "apps.h"
#include "lm_fonts.h"
#include "lm_widgets.h"
#include "music_manager.h"
#include "log.h"

const int32_t app_defaults[S_COUNT] = {
    [LM_S_BRIGHTNESS] = 80,
    [LM_S_INVERT]     = 0,
    [LM_S_AUTOSLEEP]  = 30,
    [LM_S_MOTION]     = 100,
    [LM_S_VIBRATE]    = 1,
    [S_SOUND]         = 1,
    [S_USB]           = 0,
    [S_PLAY_MODE]     = 0,
    [S_VOLUME]        = 20,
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
    if (!lm_setting(ui, S_SOUND)) {                   /* muted speaker */
        x -= 16;
        lm_box(g, x, y + 5, 3, 4);
        lm_line(g, x + 3, y + 5, x + 6, y + 2);
        lm_line(g, x + 3, y + 8, x + 6, y + 11);
        lm_vline(g, x + 6, y + 2, 10);
        lm_line(g, x + 9, y + 3, x + 13, y + 10);
        lm_line(g, x + 9, y + 10, x + 13, y + 3);
    }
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
}

void app_init_hooks(lm_ui_t *ui)
{
    MusicMgr_Init();
    lm_subscribe(&ui->settings, app_setting_changed, NULL);
    MusicMgr_SetMode((uint8_t)lm_setting(ui, S_PLAY_MODE));
    MusicMgr_SetVolume((uint8_t)lm_setting(ui, S_VOLUME));
}
