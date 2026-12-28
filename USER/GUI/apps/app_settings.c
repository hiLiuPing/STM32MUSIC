/* Settings tree: declarative menus + dialogs/sheets for auto sleep, display and USB storage. */
#include <stdio.h>

#include "apps.h"
#include "lm_menu.h"
#include "lm_overlay.h"
#include "power_app.h"
#include "usb_msc_app.h"
#include "music_manager.h"
#include "user_StorageTask.h"

/* ---- auto sleep sheet（0~600s，步进 30s，0 = 不息屏）----------------- */
static void on_autosleep(lm_ui_t *ui, int32_t v, void *ctx) { (void)ctx; lm_setting_set(ui, LM_S_AUTOSLEEP, v); }

static void open_autosleep(lm_menu_t *m, int i)
{
    (void)i;
    int32_t v = lm_setting(m->base.ui, LM_S_AUTOSLEEP);
    if (v < 0) v = 0;
    if (v > 600) v = 600;
    if (v > 0) v = ((v + 29) / 30) * 30;   /* 对齐到 30s 步进 */
    if (v > 600) v = 600;
    lm_sheet_desc_t d = { "Auto sleep", v, 0, 600, 30, on_autosleep, 0, "s", LM_SHEET_ICON_CLOCK };
    lm_sheet(m->base.ui, &d);
}

static void fmt_autosleep(lm_ui_t *ui, char *out, int n)
{
    int32_t v = lm_setting(ui, LM_S_AUTOSLEEP);

    if (v <= 0)
    {
        snprintf(out, (size_t)n, "OFF");
    }
    else if (v < 60)
    {
        snprintf(out, (size_t)n, "%lds", (long)v);
    }
    else if ((v % 60) == 0)
    {
        snprintf(out, (size_t)n, "%ldm", (long)(v / 60));
    }
    else
    {
        snprintf(out, (size_t)n, "%ldm%02lds", (long)(v / 60), (long)(v % 60));
    }
}

/* ---- power off dialog -------------------------------------------------- */
static void power_off_done(lm_ui_t *ui, int choice, void *ctx)
{
    (void)ui;
    (void)ctx;
    if (choice != 1) return;
    Power_App_Off();
}

static void open_power_off(lm_menu_t *m, int i)
{
    (void)i;
    float r[4];
    lm_menu_focus(m, r);
    lm_dialog_desc_t d = { "Power off", "Power off device?", { "Cancel", "Power off" }, 0, 1, 0.8f,
                           "Powering off", r[0] + r[2] / 2, r[1] + r[3] / 2, power_off_done, 0 };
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
static const lm_option_t MOTION_OPTS[] = { {100, "Normal"}, {50, "Slow"}, {150, "Fast"} };

static const lm_menu_item_t DISPLAY_ITEMS[] = {
    LM_ITEM_TOGGLE("Invert", LM_S_INVERT),
    LM_ITEM_OPTION("Motion", LM_S_MOTION, MOTION_OPTS),
};
static LM_MENU_DEFINE(s_display, "Display", DISPLAY_ITEMS);

/* Music 相关设置（音源/音量/播放模式/播放全部/重建索引）已移至 Music 页面长按 OK 弹出。 */
static const lm_menu_item_t SETTINGS_ITEMS[] = {
    LM_ITEM_SHEET("Auto sleep", open_autosleep, fmt_autosleep),
    LM_ITEM_TOGGLE_ASYNC("USB storage", S_USB, 1100, usb_storage_done),
    LM_ITEM_SUBMENU("Display", &s_display.base),
    LM_ITEM_ACTION("Power off", open_power_off),
};
static LM_MENU_DEFINE(s_settings, "Settings", SETTINGS_ITEMS);

lm_page_t *app_settings(void) { return &s_settings.base; }
