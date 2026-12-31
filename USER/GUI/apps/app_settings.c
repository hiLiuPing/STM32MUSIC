/* Settings tree: declarative menus + dialogs/sheets for time, timer off,
 * auto sleep, display, USB storage, about and power off. */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "bt_autooff_app.h"
#include "data_app.h"
#include "fw_info.h"
#include "lm_fonts.h"
#include "lm_menu.h"
#include "lm_overlay.h"
#include "lm_widgets.h"
#include "lumen_port.h"
#include "power_app.h"
#include "usb_msc_app.h"
#include "music_manager.h"
#include "user_StorageTask.h"

/* ================================================================ 时间设置页面 */
#define TIME_FIELDS     6
#define TIME_ROW_H      19.f
#define TIME_TOP        30.f

enum { TF_YEAR = 0, TF_MONTH, TF_DAY, TF_HOUR, TF_MIN, TF_SEC };

static const char *const TIME_LABELS[TIME_FIELDS] = {
    "Year", "Month", "Day", "Hour", "Minute", "Second",
};

typedef struct {
    lm_page_t base;
    lm_datetime_t dt;
    uint8_t sel;
    bool editing;
    lm_spring_t cur;
    lm_spring_t press;
} time_page_t;

static uint8_t time_days_in_month(uint16_t year, uint8_t month)
{
    static const uint8_t dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint8_t d = dm[(month >= 1U && month <= 12U) ? (month - 1U) : 0U];
    bool leap = (((year % 4U) == 0U) && ((year % 100U) != 0U)) || ((year % 400U) == 0U);

    if ((month == 2U) && leap)
    {
        d = 29U;
    }
    return d;
}

static void time_clamp_days(time_page_t *t)
{
    uint8_t md = time_days_in_month(t->dt.year, t->dt.month);

    if (t->dt.day < 1U)
    {
        t->dt.day = 1U;
    }
    if (t->dt.day > md)
    {
        t->dt.day = md;
    }
}

static void time_adjust(time_page_t *t, int d)
{
    switch (t->sel)
    {
    case TF_YEAR:
    {
        int y = (int)t->dt.year + d;
        if (y < 2000) y = 2099;
        if (y > 2099) y = 2000;
        t->dt.year = (uint16_t)y;
        break;
    }
    case TF_MONTH:
    {
        int m = (int)t->dt.month + d;
        if (m < 1) m = 12;
        if (m > 12) m = 1;
        t->dt.month = (uint8_t)m;
        break;
    }
    case TF_DAY:
    {
        int md = (int)time_days_in_month(t->dt.year, t->dt.month);
        int day = (int)t->dt.day + d;
        if (day < 1) day = md;
        if (day > md) day = 1;
        t->dt.day = (uint8_t)day;
        break;
    }
    case TF_HOUR:
    {
        int h = (int)t->dt.hour + d;
        if (h < 0) h = 23;
        if (h > 23) h = 0;
        t->dt.hour = (uint8_t)h;
        break;
    }
    case TF_MIN:
    {
        int m = (int)t->dt.min + d;
        if (m < 0) m = 59;
        if (m > 59) m = 0;
        t->dt.min = (uint8_t)m;
        break;
    }
    case TF_SEC:
    default:
    {
        int s = (int)t->dt.sec + d;
        if (s < 0) s = 59;
        if (s > 59) s = 0;
        t->dt.sec = (uint8_t)s;
        break;
    }
    }
    time_clamp_days(t);
}

static void time_enter(lm_page_t *p)
{
    time_page_t *t = (time_page_t *)p;
    lm_datetime_t now;

    lm_now(p->ui, &now);
    t->dt = now;
    if (t->dt.year < 2000U) t->dt.year = 2000U;
    if (t->dt.year > 2099U) t->dt.year = 2099U;
    if ((t->dt.month < 1U) || (t->dt.month > 12U)) t->dt.month = 1U;
    time_clamp_days(t);
    if (t->dt.hour > 23U) t->dt.hour = 23U;
    if (t->dt.min > 59U) t->dt.min = 59U;
    if (t->dt.sec > 59U) t->dt.sec = 59U;
    t->sel = TF_YEAR;
    t->editing = false;
    lm_spring_init(&t->cur, LM_MOTION_SNAPPY, 0.f, TIME_ROW_H);
    lm_spring_init(&t->press, LM_MOTION_PRESS, 0.f, 10.f);
}

static bool time_key(lm_page_t *p, lm_event_t e)
{
    time_page_t *t = (time_page_t *)p;
    lm_ui_t *ui = p->ui;

    if (((e.key == LM_KEY_PREV) || (e.key == LM_KEY_NEXT)) && lm_ev_step(e))
    {
        int d = (e.key == LM_KEY_PREV) ? -1 : 1;

        if (t->editing)
        {
            time_adjust(t, d);
            lm_haptic(ui);
        }
        else
        {
            int n = (int)t->sel + d;
            if (n < 0) n = TIME_FIELDS - 1;
            if (n >= TIME_FIELDS) n = 0;
            t->sel = (uint8_t)n;
            lm_spring_set(&t->cur, (float)n);
        }
        return true;
    }

    if ((e.key == LM_KEY_OK) && (e.kind == LM_PRESS))
    {
        lm_spring_poke(&t->press, 1.f);
        t->editing = !t->editing;
        lm_haptic(ui);
        return true;
    }

    if ((e.key == LM_KEY_BACK) && (e.kind == LM_PRESS))
    {
        if (t->editing)
        {
            t->editing = false;
            return true;
        }
        if (RTC_SetDateTime(t->dt.year, t->dt.month, t->dt.day,
                            t->dt.hour, t->dt.min, t->dt.sec) == 0)
        {
            lm_toast(ui, "Time saved", LM_ICON_CHECK);
        }
        else
        {
            lm_toast(ui, "Time set failed", LM_ICON_INFO);
        }
        lm_pop(ui);
        return true;
    }
    return false;
}

static void time_update(lm_page_t *p, float dt)
{
    time_page_t *t = (time_page_t *)p;

    lm_spring_update(&t->cur, dt);
    lm_spring_update(&t->press, dt);
}

static void time_render(lm_page_t *p, lm_gfx_t *g)
{
    time_page_t *t = (time_page_t *)p;
    char buf[16];

    lm_draw_chevron(g, 6, 14, false, 3);
    lm_font(g, LM_FONT_UI);
    lm_text(g, 24, 4, p->title);
    lm_font(g, LM_FONT_TINY);
    lm_text_right(g, LM_W - 12, 8, t->editing ? "EDIT" : "SELECT");
    lm_dotted_hline(g, 0, 24, LM_W, 3);

    for (int i = 0; i < TIME_FIELDS; i++)
    {
        float ry = TIME_TOP + (float)i * TIME_ROW_H;

        lm_font(g, LM_FONT_UI);
        lm_text(g, 18, ry + 2, TIME_LABELS[i]);
        switch (i)
        {
        case TF_YEAR:  snprintf(buf, sizeof(buf), "%04u", (unsigned)t->dt.year); break;
        case TF_MONTH: snprintf(buf, sizeof(buf), "%02u", (unsigned)t->dt.month); break;
        case TF_DAY:   snprintf(buf, sizeof(buf), "%02u", (unsigned)t->dt.day); break;
        case TF_HOUR:  snprintf(buf, sizeof(buf), "%02u", (unsigned)t->dt.hour); break;
        case TF_MIN:   snprintf(buf, sizeof(buf), "%02u", (unsigned)t->dt.min); break;
        default:       snprintf(buf, sizeof(buf), "%02u", (unsigned)t->dt.sec); break;
        }
        lm_text_right(g, LM_W - 26, ry + 2, buf);

        if (t->editing && (i == (int)t->sel))
        {
            int w = lm_text_w(g, buf);
            float cy = ry + 10.f;
            lm_draw_chevron(g, LM_W - 26.f - (float)w - 12.f, cy, false, 3);
            lm_draw_chevron(g, LM_W - 16.f, cy, true, 3);
        }
    }

    /* 选中行 XOR 胶囊：在行内容之后绘制，反色整行 */
    {
        float pr = t->press.value;
        float ry = TIME_TOP + t->cur.value * TIME_ROW_H;
        lm_gfx_mode(g, LM_XOR);
        lm_rbox(g, 10.f + 2.f * pr, ry + 0.5f * pr, (float)LM_W - 20.f - 4.f * pr,
                TIME_ROW_H - 2.f - pr, 7.f);
        lm_gfx_mode(g, LM_SET);
    }

    lm_font(g, LM_FONT_TINY);
    lm_text_center(g, LM_W / 2.f, 151.f,
                   t->editing ? "PREV/NEXT CHANGE   OK DONE"
                              : "PREV/NEXT SELECT  OK EDIT  BACK SAVE");
}

static const lm_page_ops_t TIME_OPS = {
    time_enter, 0, 0, time_key, time_update, time_render, 0, 0, 0
};

static time_page_t s_time __attribute__((section(".ccmram"))) = {
    { &TIME_OPS, "Set Time", 0, 0 }
};

/* ================================================================ 关于页面 */
static void fmt_build_time(char *out, size_t n)
{
    static const char *const MON[12] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec",
    };
    const char *d = FW_BUILD_DATE_STR;     /* "Mmm dd yyyy" */
    const char *tm = FW_BUILD_TIME_STR;    /* "hh:mm:ss"    */
    int mon = 1;
    int day = (d[4] == ' ') ? (d[5] - '0') : ((d[4] - '0') * 10 + (d[5] - '0'));
    int year = (d[7] - '0') * 1000 + (d[8] - '0') * 100 + (d[9] - '0') * 10 + (d[10] - '0');
    int hh = (tm[0] - '0') * 10 + (tm[1] - '0');
    int mm = (tm[3] - '0') * 10 + (tm[4] - '0');

    for (int i = 0; i < 12; i++)
    {
        if (strncmp(d, MON[i], 3) == 0)
        {
            mon = i + 1;
            break;
        }
    }
    snprintf(out, n, "%04d-%02d-%02d %02d:%02d", year, mon, day, hh, mm);
}

static void about_render(lm_page_t *p, lm_gfx_t *g)
{
    char upd[24];

    lm_draw_chevron(g, 6, 14, false, 3);
    lm_font(g, LM_FONT_UI);
    lm_text(g, 24, 4, p->title);
    lm_dotted_hline(g, 0, 24, LM_W, 3);

    lm_font(g, LM_FONT_LOGO);
    lm_text(g, 20, 28, "HIFI");
    lm_font(g, LM_FONT_TINY);
    lm_text(g, 24, 80, "HIFI MUSIC PLAYER");

    lm_font(g, LM_FONT_UI);
    lm_text(g, 16, 96, "Firmware");
    lm_text_right(g, LM_W - 16, 96, FW_VERSION_STR);
    lm_dotted_hline(g, 16, 117, LM_W - 32, 5);

    lm_text(g, 16, 122, "Updated");
    fmt_build_time(upd, sizeof(upd));
    lm_text_right(g, LM_W - 16, 122, upd);
    lm_dotted_hline(g, 16, 143, LM_W - 32, 5);

    lm_font(g, LM_FONT_TINY);
    lm_text_center(g, LM_W / 2.f, 151, "STM32F407VET6  ST7305");
}

static const lm_page_ops_t ABOUT_OPS = {
    0, 0, 0, 0, 0, about_render, 0, 0, 0
};

static lm_page_t s_about = { &ABOUT_OPS, "About", 0, 0 };

/* ================================================================ 设置项 */
static void open_time_page(lm_menu_t *m, int i)
{
    (void)i;
    lm_push(m->base.ui, &s_time.base, LM_TR_SLIDE);
}

static void fmt_time_row(lm_ui_t *ui, char *out, int n)
{
    lm_datetime_t now;

    lm_now(ui, &now);
    snprintf(out, (size_t)n, "%02u-%02u %02u:%02u",
             (unsigned)now.month, (unsigned)now.day,
             (unsigned)now.hour, (unsigned)now.min);
}

/* ---- timer off sheet（1~5 小时，步进 1 小时，默认 2 小时）------------ */
static void on_timeroff(lm_ui_t *ui, int32_t v, void *ctx) { (void)ctx; lm_setting_set(ui, S_TIMER_OFF, v); }

static void open_timeroff(lm_menu_t *m, int i)
{
    (void)i;
    int32_t v = lm_setting(m->base.ui, S_TIMER_OFF);
    if (v < 1) v = 1;
    if (v > 5) v = 5;
    lm_sheet_desc_t d = { "Timer off", v, 1, 5, 1, on_timeroff, 0, "h", LM_SHEET_ICON_CLOCK };
    lm_sheet(m->base.ui, &d);
}

static void fmt_timeroff(lm_ui_t *ui, char *out, int n)
{
    uint32_t rem;
    uint32_t mins, h, m;

    (void)ui;
    rem = Lumen_TimerOff_RemainingSec();
    if (rem == 0U)
    {
        snprintf(out, (size_t)n, "--");
        return;
    }
    mins = (rem + 59U) / 60U;          /* 向上取整到分钟，避免每秒跳变 */
    h = mins / 60U;
    m = mins % 60U;
    if (h > 0U)
    {
        snprintf(out, (size_t)n, "%luh%02lum", (unsigned long)h, (unsigned long)m);
    }
    else
    {
        snprintf(out, (size_t)n, "%lum", (unsigned long)m);
    }
}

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

/* ---- BT auto off sheet（30~600s，步进 30s，默认 180s）---------------- */
static void on_btautooff(lm_ui_t *ui, int32_t v, void *ctx) { (void)ctx; lm_setting_set(ui, S_BT_AUTO_OFF, v); }

static void open_btautooff(lm_menu_t *m, int i)
{
    (void)i;
    int32_t v = lm_setting(m->base.ui, S_BT_AUTO_OFF);
    if (v < (int32_t)BT_AUTOOFF_MIN_SEC) v = (int32_t)BT_AUTOOFF_MIN_SEC;
    if (v > (int32_t)BT_AUTOOFF_MAX_SEC) v = (int32_t)BT_AUTOOFF_MAX_SEC;
    v = ((v + (int32_t)BT_AUTOOFF_STEP_SEC - 1) / (int32_t)BT_AUTOOFF_STEP_SEC) * (int32_t)BT_AUTOOFF_STEP_SEC;
    if (v > (int32_t)BT_AUTOOFF_MAX_SEC) v = (int32_t)BT_AUTOOFF_MAX_SEC;
    lm_sheet_desc_t d = { "BT auto off", v, (int32_t)BT_AUTOOFF_MIN_SEC,
                          (int32_t)BT_AUTOOFF_MAX_SEC, (int32_t)BT_AUTOOFF_STEP_SEC,
                          on_btautooff, 0, "s", LM_SHEET_ICON_CLOCK };
    lm_sheet(m->base.ui, &d);
}

static void fmt_btautooff(lm_ui_t *ui, char *out, int n)
{
    int32_t v = lm_setting(ui, S_BT_AUTO_OFF);

    if (v < 60)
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
    LM_ITEM_SHEET("Time", open_time_page, fmt_time_row),
    LM_ITEM_SHEET("Timer off", open_timeroff, fmt_timeroff),
    LM_ITEM_SHEET("Auto sleep", open_autosleep, fmt_autosleep),
    LM_ITEM_SHEET("BT auto off", open_btautooff, fmt_btautooff),
    LM_ITEM_TOGGLE("Language", S_LANGUAGE),
    LM_ITEM_TOGGLE_ASYNC("USB storage", S_USB, 1100, usb_storage_done),
    LM_ITEM_SUBMENU("Display", &s_display.base),
    LM_ITEM_SUBMENU("About", &s_about),
    LM_ITEM_ACTION("Power off", open_power_off),
};
static LM_MENU_DEFINE(s_settings, "Settings", SETTINGS_ITEMS);

lm_page_t *app_settings(void) { return &s_settings.base; }
