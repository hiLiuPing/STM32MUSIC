/* Settings tree: declarative menus + dialogs/sheets for brightness, music and USB storage. */
#include <stdio.h>

#include "apps.h"
#include "lm_menu.h"
#include "lm_overlay.h"
#include "usb_msc_app.h"
#include "music_manager.h"
#include "user_StorageTask.h"

/* ---- brightness sheet ------------------------------------------------ */
static void on_brightness(lm_ui_t *ui, int32_t v, void *ctx) { (void)ctx; lm_setting_set(ui, LM_S_BRIGHTNESS, v); }

static void open_brightness(lm_menu_t *m, int i)
{
    (void)i;
    lm_sheet_desc_t d = { "Brightness", lm_setting(m->base.ui, LM_S_BRIGHTNESS), 10, 100, 10, on_brightness, 0 };
    lm_sheet(m->base.ui, &d);
}

static void fmt_brightness(lm_ui_t *ui, char *out, int n)
{
    snprintf(out, (size_t)n, "%d%%", (int)lm_setting(ui, LM_S_BRIGHTNESS));
}

/* ---- volume sheet ---------------------------------------------------- */
static void on_volume(lm_ui_t *ui, int32_t v, void *ctx) { (void)ctx; lm_setting_set(ui, S_VOLUME, v); }

static void open_volume(lm_menu_t *m, int i)
{
    (void)i;
    lm_sheet_desc_t d = { "Volume", lm_setting(m->base.ui, S_VOLUME), 0, 100, 10, on_volume, 0 };
    lm_sheet(m->base.ui, &d);
}

static void fmt_volume(lm_ui_t *ui, char *out, int n)
{
    snprintf(out, (size_t)n, "%d%%", (int)lm_setting(ui, S_VOLUME));
}

/* ---- music actions --------------------------------------------------- */
static void play_all(lm_menu_t *m, int i)
{
    (void)i;
    if (MusicMgr_IsLibraryValid() == false || MusicMgr_GetLibrarySongCount() == 0U) {
        lm_toast(m->base.ui, "No music - rebuild index", LM_ICON_INFO);
        return;
    }
    MusicMgr_PlayAll();
    lm_toast(m->base.ui, "Playing all", LM_ICON_CHECK);
}

static void rebuild_done(lm_ui_t *ui, int choice, void *ctx)
{
    (void)ctx;
    if (choice != 1) return;
    if (MusicMgr_RebuildLibrary() != 0) {
        lm_toast(ui, "Rebuild busy", LM_ICON_INFO);
        return;
    }
    lm_toast(ui, "Rebuilding index", LM_ICON_INFO);
}

static void open_rebuild(lm_menu_t *m, int i)
{
    (void)i;
    if (MusicMgr_IsRebuilding()) {
        lm_toast(m->base.ui, "Rebuild in progress", LM_ICON_INFO);
        return;
    }
    float r[4];
    lm_menu_focus(m, r);
    lm_dialog_desc_t d = { "Rebuild index", "Stop playback and scan SD?", { "Cancel", "Rebuild" }, 0, 1, 1.0f,
                           "Rebuilding", r[0] + r[2] / 2, r[1] + r[3] / 2, rebuild_done, 0 };
    lm_dialog(m->base.ui, &d);
}

/* ---- reset dialog ------------------------------------------------------ */
static void reset_done(lm_ui_t *ui, int choice, void *ctx)
{
    (void)ctx;
    if (choice != 1) return;
    MusicMgr_Stop();
    for (int k = 0; k < S_COUNT; k++) lm_setting_set(ui, k, app_defaults[k]);   /* observers animate */
    if (USB_MSC_App_IsEnabled() != 0) {
        (void)USB_MSC_App_SetEnabled(0u);        /* 默认关闭 U 盘模式，恢复本地卷 */
        StorageTask_ResumeFromUsb();
    }
    lm_toast(ui, "Settings reset", LM_ICON_CHECK);
}

static void open_reset(lm_menu_t *m, int i)
{
    (void)i;
    float r[4];
    lm_menu_focus(m, r);
    lm_dialog_desc_t d = { "Reset settings", "Restore defaults?", { "Cancel", "Reset" }, 0, 1, 1.1f,
                           "Resetting", r[0] + r[2] / 2, r[1] + r[3] / 2, reset_done, 0 };
    lm_dialog(m->base.ui, &d);
}

/* 打开：停止播放、挂起 StorageTask（关闭文件/释放 FatFs 卷）并连接电脑（U 盘模式）；
 * 关闭：断开 USB 并恢复 StorageTask（重新加载音乐库信息）。 */
static void usb_storage_done(lm_ui_t *ui, int32_t on)
{
    if (on) {
        if (MusicMgr_IsRebuilding()) {
            lm_setting_set(ui, S_USB, 0);
            lm_toast(ui, "Index rebuilding", LM_ICON_INFO);
            return;
        }
        MusicMgr_Stop();
        if (StorageTask_SuspendForUsb(1500u) != 0) {
            lm_setting_set(ui, S_USB, 0);
            lm_toast(ui, "Storage busy", LM_ICON_INFO);
            return;
        }
        if (USB_MSC_App_SetEnabled(1u) != 0) {
            StorageTask_ResumeFromUsb();
            lm_setting_set(ui, S_USB, 0);
            lm_toast(ui, "USB storage failed", LM_ICON_INFO);
            return;
        }
        lm_toast(ui, "USB storage on", LM_ICON_CHECK);
    } else {
        (void)USB_MSC_App_SetEnabled(0u);
        StorageTask_ResumeFromUsb();
        lm_toast(ui, "USB storage off", LM_ICON_CHECK);
    }
}

/* ---- tables (const: live in flash) ---------------------------------- */
static const lm_option_t SLEEP_OPTS[] = { {15, "15s"}, {30, "30s"}, {60, "60s"}, {0, "Never"} };
static const lm_option_t MOTION_OPTS[] = { {100, "Normal"}, {50, "Slow"}, {150, "Fast"} };
static const lm_option_t MODE_OPTS[] = {
    { PLAY_MODE_ORDER,      "Order" },
    { PLAY_MODE_REPEAT_ONE, "Repeat 1" },
    { PLAY_MODE_REPEAT_ALL, "Repeat all" },
    { PLAY_MODE_SHUFFLE,    "Shuffle" },
};

static const lm_menu_item_t DISPLAY_ITEMS[] = {
    LM_ITEM_TOGGLE("Invert", LM_S_INVERT),
    LM_ITEM_OPTION("Auto sleep", LM_S_AUTOSLEEP, SLEEP_OPTS),
    LM_ITEM_OPTION("Motion", LM_S_MOTION, MOTION_OPTS),
};
static LM_MENU_DEFINE(s_display, "Display", DISPLAY_ITEMS);

static const lm_menu_item_t MUSIC_ITEMS[] = {
    LM_ITEM_OPTION("Play mode", S_PLAY_MODE, MODE_OPTS),
    LM_ITEM_SHEET("Volume", open_volume, fmt_volume),
    LM_ITEM_ACTION("Play all", play_all),
    LM_ITEM_ACTION("Rebuild index", open_rebuild),
};
static LM_MENU_DEFINE(s_music, "Music", MUSIC_ITEMS);

static const lm_menu_item_t SETTINGS_ITEMS[] = {
    LM_ITEM_SHEET("Brightness", open_brightness, fmt_brightness),
    LM_ITEM_TOGGLE("Sound", S_SOUND),
    LM_ITEM_TOGGLE("Vibration", LM_S_VIBRATE),
    LM_ITEM_TOGGLE_ASYNC("USB storage", S_USB, 1100, usb_storage_done),
    LM_ITEM_SUBMENU("Music", &s_music.base),
    LM_ITEM_SUBMENU("Display", &s_display.base),
    LM_ITEM_ACTION("Reset", open_reset),
};
static LM_MENU_DEFINE(s_settings, "Settings", SETTINGS_ITEMS);

lm_page_t *app_settings(void) { return &s_settings.base; }
