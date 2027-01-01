/* Music player: real playback state (MusicManager) + vinyl / VU visuals.
 * 长按中键（OK）弹出 Music 设置面板：音源切换（内部 MP3 软解 / 外部蓝牙输入）、
 * MP3 音量（0~100，步进 2）、播放模式、播放全部、重建索引。 */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "app_i18n.h"
#include "lm_fonts.h"
#include "lm_math.h"
#include "lm_menu.h"
#include "lm_overlay.h"
#include "lm_widgets.h"
#include "music_manager.h"
#include "music_fft_app.h"
#include "audio_source_app.h"
#include "sys_state_app.h"
#include "lyric_app.h"
#include "audio_eq_app.h"
#include "log.h"

enum { NB = MUSIC_FFT_BAR_COUNT };

/* ================================================================ Music 设置面板 */
#define MS_N            6
#define MS_PX           28.f
#define MS_PY           4.f
#define MS_PW           328.f
#define MS_PH           160.f
#define MS_ROW_Y        31.f
#define MS_ROW_H        18.f

enum { MS_ROW_SOURCE = 0, MS_ROW_VOLUME, MS_ROW_MODE, MS_ROW_EQ, MS_ROW_PLAYALL, MS_ROW_REBUILD };

static const char *const MS_LABELS[MS_N] = {
    "Source", "MP3 Volume", "Play mode", "Equalizer", "Play all", "Rebuild index",
};

static const lm_option_t MS_MODE_OPTS[] = {
    { PLAY_MODE_ORDER,      "ORDER" },
    { PLAY_MODE_REPEAT_ONE, "REPEAT 1" },
    { PLAY_MODE_REPEAT_ALL, "REPEAT ALL" },
    { PLAY_MODE_SHUFFLE,    "SHUFFLE" },
};

typedef struct
{
    lm_overlay_t base;
    int sel;
    lm_spring_t open;      /* 0 关闭 -> 1 打开 */
    lm_spring_t sel_y;     /* 选中行位置（行号） */
    lm_spring_t press;
    lm_spring_t sw;        /* 音源开关 */
    lm_roll_t val[4];      /* 0=Source 1=Volume 2=Play mode 3=Equalizer */
} ms_overlay_t;

static ms_overlay_t s_ms;
static bool s_ms_open;
static bool s_ms_reopen;    /* 从均衡器页返回时重新打开设置面板 */

/* KeyManllegeTask 查询：Music 设置面板打开期间按键由面板消费，不做蓝牙控制分发。 */
bool app_music_is_settings_open(void)
{
    return s_ms_open;
}

static const char *ms_mode_label(int32_t v)
{
    for (unsigned i = 0; i < sizeof(MS_MODE_OPTS) / sizeof(MS_MODE_OPTS[0]); i++)
    {
        if (MS_MODE_OPTS[i].value == v)
        {
            return MS_MODE_OPTS[i].label;
        }
    }
    return "ORDER";
}

static void ms_value_text(lm_ui_t *ui, int row, char *out, int n)
{
    if (row == MS_ROW_SOURCE)
    {
        snprintf(out, (size_t)n, "%s", lm_setting(ui, S_AUDIO_SRC) ? "BT" : "MP3");
    }
    else if (row == MS_ROW_VOLUME)
    {
        /* 蓝牙输入时软件音量不生效（BT 直通 DAC，固定 0dB），显示 -- 避免误解 */
        if (AudioSource_IsBt())
        {
            snprintf(out, (size_t)n, "--");
        }
        else
        {
            snprintf(out, (size_t)n, "%d%%", (int)lm_setting(ui, S_VOLUME));
        }
    }
    else if (row == MS_ROW_MODE)
    {
        snprintf(out, (size_t)n, "%s", ms_mode_label(lm_setting(ui, S_PLAY_MODE)));
    }
    else if (row == MS_ROW_EQ)
    {
        snprintf(out, (size_t)n, "%s", AudioEQ_PresetName((uint8_t)lm_setting(ui, S_EQ_PRESET)));
    }
    else
    {
        out[0] = '\0';
    }
}

static void ms_begin_close(void)
{
    if (!s_ms_open || s_ms.base.closing)
    {
        return;
    }
    s_ms.base.closing = true;
    lm_spring_set(&s_ms.open, 0.f);
}

static void ms_on_volume(lm_ui_t *ui, int32_t v, void *ctx)
{
    (void)ctx;
    lm_setting_set(ui, S_VOLUME, v);
}

static void ms_open_volume(ms_overlay_t *s)
{
    lm_ui_t *ui = s->base.ui;
    int32_t v = lm_setting(ui, S_VOLUME);

    if (v < 0) v = 0;
    if (v > 100) v = 100;
    v = ((v + 1) / 2) * 2;      /* 对齐到 2 的步进 */
    if (v > 100) v = 100;

    lm_sheet_desc_t d = { "MP3 Volume", v, 0, 100, 2, ms_on_volume, 0, "%", LM_SHEET_ICON_SUN };
    lm_sheet(ui, &d);
}

static void ms_play_all(lm_ui_t *ui)
{
    if (AudioSource_IsBt())
    {
        lm_toast(ui, "Bluetooth input active", LM_ICON_INFO);
        return;
    }
    if (!MusicMgr_IsLibraryValid() || (MusicMgr_GetLibrarySongCount() == 0U))
    {
        lm_toast(ui, "No music - rebuild index", LM_ICON_INFO);
        return;
    }
    MusicMgr_PlayAll();
    lm_toast(ui, "Playing all", LM_ICON_CHECK);
    ms_begin_close();
}

static void ms_rebuild_done(lm_ui_t *ui, int choice, void *ctx)
{
    (void)ctx;
    if (choice != 1)
    {
        return;
    }
    if (MusicMgr_RebuildLibrary() != 0)
    {
        lm_toast(ui, "Rebuild busy", LM_ICON_INFO);
        return;
    }
    lm_toast(ui, "Rebuilding index", LM_ICON_INFO);
}

static void ms_open_rebuild(ms_overlay_t *s)
{
    lm_ui_t *ui = s->base.ui;

    if (MusicMgr_IsRebuilding())
    {
        lm_toast(ui, "Rebuild in progress", LM_ICON_INFO);
        return;
    }
    float ox = MS_PX + MS_PW * 0.5f;
    float oy = MS_PY + MS_ROW_Y + (float)MS_ROW_REBUILD * MS_ROW_H + MS_ROW_H * 0.5f;
    lm_dialog_desc_t d = { "Rebuild index", "Stop playback and scan SD?", { "Cancel", "Rebuild" }, 0, 1, 1.0f,
                           "Rebuilding", ox, oy, ms_rebuild_done, 0 };
    lm_dialog(ui, &d);
}

static void ms_activate(ms_overlay_t *s, int row)
{
    lm_ui_t *ui = s->base.ui;

    switch (row)
    {
    case MS_ROW_SOURCE:
        lm_setting_set(ui, S_AUDIO_SRC, lm_setting(ui, S_AUDIO_SRC) ? 0 : 1);
        lm_haptic(ui);
        lm_toast(ui, AudioSource_IsBt() ? "Bluetooth input" : "MP3 soft decode", LM_ICON_CHECK);
        break;

    case MS_ROW_VOLUME:
        if (AudioSource_IsBt())
        {
            /* 蓝牙音源由外部设备输出固定电平，MP3 Volume 只作用于内部软解 */
            lm_toast(ui, "BT volume: use source device", LM_ICON_INFO);
            return;
        }
        ms_open_volume(s);
        break;

    case MS_ROW_MODE:
    {
        int32_t v = lm_setting(ui, S_PLAY_MODE);
        unsigned k = 0U;
        const unsigned cnt = (unsigned)(sizeof(MS_MODE_OPTS) / sizeof(MS_MODE_OPTS[0]));
        for (; k < cnt; k++)
        {
            if (MS_MODE_OPTS[k].value == v)
            {
                break;
            }
        }
        lm_setting_set(ui, S_PLAY_MODE, MS_MODE_OPTS[(k + 1U) % cnt].value);
        lm_haptic(ui);
        break;
    }

    case MS_ROW_EQ:
        /* 关闭面板并进入均衡器设置页；返回时由 music_resume 重新打开设置面板 */
        s->base.dead = true;
        s_ms_open = false;
        s_ms_reopen = true;
        lm_push(ui, app_eq(), LM_TR_SLIDE);
        break;

    case MS_ROW_PLAYALL:
        ms_play_all(ui);
        break;

    case MS_ROW_REBUILD:
        ms_open_rebuild(s);
        break;

    default:
        break;
    }
}

static void ms_move(ms_overlay_t *s, int d)
{
    int n = s->sel + d;

    if ((n < 0) || (n >= MS_N))
    {
        n = (n + MS_N) % MS_N;
        lm_haptic(s->base.ui);
    }
    s->sel = n;
    lm_spring_set(&s->sel_y, (float)n);
}

static void ms_key(lm_overlay_t *o, lm_event_t e)
{
    ms_overlay_t *s = (ms_overlay_t *)o;

    if (o->closing)
    {
        return;
    }
    if (((e.key == LM_KEY_PREV) || (e.key == LM_KEY_NEXT)) && lm_ev_step(e))
    {
        ms_move(s, (e.key == LM_KEY_PREV) ? -1 : 1);
        return;
    }
    if ((e.key == LM_KEY_OK) && (e.kind == LM_PRESS))
    {
        lm_spring_poke(&s->press, 1.f);
        ms_activate(s, s->sel);
        return;
    }
    if ((e.key == LM_KEY_BACK) && (e.kind == LM_PRESS))
    {
        ms_begin_close();
        return;
    }
}

static void ms_update(lm_overlay_t *o, float dt)
{
    ms_overlay_t *s = (ms_overlay_t *)o;
    lm_ui_t *ui = o->ui;

    lm_spring_update(&s->open, dt);
    lm_spring_update(&s->sel_y, dt);
    lm_spring_update(&s->press, dt);
    lm_spring_set(&s->sw, lm_setting(ui, S_AUDIO_SRC) ? 1.f : 0.f);
    lm_spring_update(&s->sw, dt);

    for (int i = 0; i < 4; i++)
    {
        char b[16];
        ms_value_text(ui, i, b, sizeof(b));
        lm_roll_set(&s->val[i], b, 1);
        lm_roll_update(&s->val[i], dt);
    }

    if (o->closing && (s->open.value <= 0.01f))
    {
        o->dead = true;
        s_ms_open = false;
    }
}

static void ms_render(lm_overlay_t *o, lm_gfx_t *g)
{
    ms_overlay_t *s = (ms_overlay_t *)o;
    float open = lm_clamp01(s->open.value);
    float yoff = (1.f - open) * 30.f;
    float px = MS_PX;
    float py = MS_PY + yoff;
    float t = o->age;

    /* 背景压暗（面板外露出的音乐页） */
    lm_buf_fade(g->target, 1.f - 0.55f * open);

    /* 卡片：先清外沿光晕，再黑框，再清内部形成白色圆角面板 */
    lm_gfx_mode(g, LM_CLEAR);
    lm_rbox(g, px - 2.f, py - 2.f, MS_PW + 4.f, MS_PH + 4.f, 14.f);
    lm_gfx_mode(g, LM_SET);
    lm_rbox(g, px, py, MS_PW, MS_PH, 12.f);
    lm_gfx_mode(g, LM_CLEAR);
    lm_rbox(g, px + 1.5f, py + 1.5f, MS_PW - 3.f, MS_PH - 3.f, 11.f);
    lm_gfx_mode(g, LM_SET);

    /* 标题：旋转小唱片 + MUSIC SETTINGS + 序号 */
    {
        float vx = px + 20.f, vy = py + 12.f;
        lm_disc(g, vx, vy, 7.f);
        lm_gfx_mode(g, LM_CLEAR);
        lm_ring(g, vx, vy, 5.f, 1.f);
        lm_arc(g, vx, vy, 3.2f, t * 2.2f, t * 2.2f + 1.1f, 1.5f);
        lm_disc(g, vx, vy, 1.4f);
        lm_gfx_mode(g, LM_SET);
    }
    lm_font(g, LM_FONT_UI);
    lm_text(g, px + 34.f, py + 6.f, "MUSIC SETTINGS");
    {
        char cnt[8];
        snprintf(cnt, sizeof(cnt), "%d/%d", s->sel + 1, MS_N);
        lm_font(g, LM_FONT_TINY);
        lm_text_right(g, px + MS_PW - 14.f, py + 9.f, cnt);
    }
    lm_dotted_hline(g, px + 12.f, py + 24.f, MS_PW - 24.f, 3);

    /* 设置行（逐行错峰入场） */
    for (int i = 0; i < MS_N; i++)
    {
        float e = lm_curve(LM_CURVE_DECEL, (t - 0.05f - (float)i * 0.035f) / 0.26f);
        float dx = (1.f - e) * 16.f;
        float ry = py + MS_ROW_Y + (float)i * MS_ROW_H;
        float ind = 2.f * lm_clamp01(1.f - lm_absf(s->sel_y.value - (float)i));

        lm_gfx_alpha(g, lm_clamp01(open * 1.6f) * lm_clamp01(e * 1.3f));
        lm_gfx_off_push(g, dx, 0.f);

        lm_font(g, LM_FONT_UI);
        lm_text(g, px + 16.f + ind, ry + 2.f, MS_LABELS[i]);

        if (i == MS_ROW_SOURCE)
        {
            /* 开关 30x16，垂直居中行高；数值右对齐到开关左侧留 10px 间距 */
            lm_roll_draw(&s->val[0], g, px + MS_PW - 54.f - (float)lm_roll_width(&s->val[0], g), ry + 2.f);
            lm_draw_toggle(g, px + MS_PW - 44.f, ry + (MS_ROW_H - 16.f) * 0.5f, s->sw.value, s->sw.vel);
        }
        else if (i == MS_ROW_VOLUME)
        {
            lm_roll_draw(&s->val[1], g, px + MS_PW - 16.f - (float)lm_roll_width(&s->val[1], g), ry + 2.f);
        }
        else if (i == MS_ROW_MODE)
        {
            lm_roll_draw(&s->val[2], g, px + MS_PW - 16.f - (float)lm_roll_width(&s->val[2], g), ry + 2.f);
        }
        else if (i == MS_ROW_EQ)
        {
            lm_roll_draw(&s->val[3], g, px + MS_PW - 32.f - (float)lm_roll_width(&s->val[3], g), ry + 2.f);
            lm_draw_chevron(g, px + MS_PW - 18.f, ry + MS_ROW_H * 0.5f, true, 4);
        }
        else
        {
            lm_draw_chevron(g, px + MS_PW - 18.f, ry + MS_ROW_H * 0.5f, true, 4);
        }

        lm_gfx_off_pop(g);
    }

    /* 选中行 XOR 胶囊：在行内容之后绘制，反色文字与控件 */
    lm_gfx_alpha(g, 1.f);
    {
        float pr = s->press.value;
        float ry = py + MS_ROW_Y + s->sel_y.value * MS_ROW_H;
        lm_gfx_mode(g, LM_XOR);
        lm_rbox(g, px + 7.f + 2.f * pr, ry + 0.5f * pr, MS_PW - 14.f - 4.f * pr, MS_ROW_H - 2.f - pr, 7.f);
        lm_gfx_mode(g, LM_SET);
    }

    /* 底部操作提示 */
    lm_gfx_alpha(g, lm_clamp01(open * 1.6f) * 0.75f);
    lm_font(g, LM_FONT_TINY);
    lm_text_center(g, px + MS_PW * 0.5f, py + MS_PH - 14.f, "OK SELECT   BACK CLOSE");
    lm_gfx_alpha(g, 1.f);
}

static const lm_overlay_ops_t MS_OPS = {
    ms_key,
    ms_update,
    ms_render,
    0,
    0
};

static void music_settings_open(lm_ui_t *ui)
{
    if ((ui == NULL) || s_ms_open)
    {
        return;
    }

    memset(&s_ms, 0, sizeof(s_ms));
    s_ms.base.ops = &MS_OPS;
    s_ms.base.ui = ui;
    s_ms.base.modal = true;
    s_ms.base.closing = false;
    s_ms.base.dead = false;
    s_ms.base.age = 0.f;
    s_ms.sel = 0;

    lm_spring_init(&s_ms.open, LM_MOTION_CAROUSEL, 0.f, 1.f);
    lm_spring_set(&s_ms.open, 1.f);
    lm_spring_init(&s_ms.sel_y, LM_MOTION_SNAPPY, 0.f, MS_ROW_H);
    lm_spring_init(&s_ms.press, LM_MOTION_PRESS, 0.f, 10.f);
    lm_spring_init(&s_ms.sw, LM_MOTION_TOGGLE, lm_setting(ui, S_AUDIO_SRC) ? 1.f : 0.f, 6.f);

    for (int i = 0; i < 4; i++)
    {
        char b[16];
        ms_value_text(ui, i, b, sizeof(b));
        lm_roll_init(&s_ms.val[i], LM_FONT_UI, b, 0.30f, 0.03f);
    }

    lm_show(ui, &s_ms.base);
    s_ms_open = true;
    log_printf("[MUSIC] settings open\r\n");
}

/* 均衡器页退出回到 Music 页时，恢复之前的 MUSIC SETTINGS 面板，
 * 使“进入设置 → 调整 EQ → 返回”后仍停留在设置项上（显示最新 EQ 预设）。 */
static void music_resume(lm_page_t *p)
{
    if (s_ms_reopen)
    {
        s_ms_reopen = false;
        music_settings_open(p->ui);
        /* 光标停在 Equalizer 行，方便连续调整或退出 */
        s_ms.sel = MS_ROW_EQ;
        lm_spring_snap(&s_ms.sel_y, (float)MS_ROW_EQ);
    }
}

/* ================================================================ Music 页面 */
typedef struct
{
    lm_page_t base;
    MusicState_t st;
    char shown_title[MUSIC_TITLE_LEN];
    char shown_lyric[LYRIC_LINE_BYTES];
    int dir;
    float angle, peaks[NB], peak_v[NB];
    lm_spring_t spin, morph, slide, flash[3], bars[NB];
    const lm_spring_t *probe_s;
    const char *probe_l;
    lm_marquee_t title;
    lm_marquee_t lyric;
} music_t;

/* 播放模式图标（与暂停键同尺寸，约 20px 高），绘于频谱条上方靠右 */
static void mode_arrow(lm_gfx_t *g, float tip_x, float tip_y, float dx, float dy, float s)
{
    float bx = tip_x - dx * s;
    float by = tip_y - dy * s;
    float px = -dy * s * 0.62f;
    float py = dx * s * 0.62f;
    float tri[6] = { tip_x, tip_y, bx + px, by + py, bx - px, by - py };

    lm_poly(g, tri, 3);
}

static void mode_order_icon(lm_gfx_t *g, float cx, float cy)
{
    for (int k = -1; k <= 1; k++)
    {
        float y = cy + (float)k * 6.f;
        lm_box(g, cx - 9.f, y - 1.f, 2.2f, 2.2f);
        lm_hline(g, cx - 5.f, y, 13.f);
    }
}

static void mode_repeat_icon(lm_gfx_t *g, float cx, float cy)
{
    const float r = 8.f;
    const float a_end = 0.55f + 5.55f;

    lm_arc(g, cx, cy, r, 0.55f, a_end, 2.f);
    mode_arrow(g, cx + lm_sinf(a_end) * r, cy - lm_cosf(a_end) * r,
               lm_cosf(a_end), lm_sinf(a_end), 3.6f);
}

static void mode_shuffle_icon(lm_gfx_t *g, float cx, float cy)
{
    lm_line(g, cx - 8.f, cy - 4.5f, cx + 4.5f, cy + 4.f);
    lm_line(g, cx - 8.f, cy + 4.5f, cx + 4.5f, cy - 4.f);
    mode_arrow(g, cx + 8.f, cy + 6.6f, 0.8f, 0.6f, 4.2f);
    mode_arrow(g, cx + 8.f, cy - 6.6f, 0.8f, -0.6f, 4.2f);
}

static void mode_icon(lm_gfx_t *g, uint8_t mode, float cx, float cy)
{
    switch ((PlayMode_t)mode)
    {
    case PLAY_MODE_REPEAT_ONE:
        mode_repeat_icon(g, cx, cy);
        lm_font(g, LM_FONT_TINY);
        lm_text_center(g, cx, cy - 5.f, "1");
        break;

    case PLAY_MODE_REPEAT_ALL:
        mode_repeat_icon(g, cx, cy);
        break;

    case PLAY_MODE_SHUFFLE:
        mode_shuffle_icon(g, cx, cy);
        break;

    case PLAY_MODE_ORDER:
    default:
        mode_order_icon(g, cx, cy);
        break;
    }
}

static bool is_active(const music_t *m, bool bt, bool bt_on)
{
    /* 蓝牙外部音源：唱片旋转跟随 MUSIC_ON（高 = 正在播放），不再恒为旋转 */
    if (bt)
    {
        return bt_on;
    }
    return m->st.playing && !m->st.paused && !m->st.buffering;
}

static void sync_title(music_t *m)
{
    const char *t;

    if (AudioSource_IsBt())
    {
        t = "Bluetooth Audio";
    }
    else
    {
        t = (m->st.title[0] != '\0') ? m->st.title : "Music";
    }
    if (strncmp(m->shown_title, t, sizeof(m->shown_title)) != 0)
    {
        snprintf(m->shown_title, sizeof(m->shown_title), "%s", t);
        lm_marquee_set(&m->title, m->shown_title);
    }
}

/* 歌名下一行的歌词：按当前播放位置从已加载的 LRC 内存表取当前行；
 * 蓝牙输入 / 无歌词时清空。表由 StorageTask 在 TRACK_LOADED 之前填充，UI 只读。 */
static void sync_lyric(music_t *m, bool bt)
{
    char buf[LYRIC_LINE_BYTES];
    const char *t;

    buf[0] = '\0';
    if (!bt && (m->st.session_id != 0U) && LyricApp_HasLyric())
    {
        int changed = 0;
        (void)LyricApp_Find(m->st.position_ms, buf, (int)sizeof(buf), &changed);
    }
    t = buf;
    if (strcmp(m->shown_lyric, t) != 0)
    {
        snprintf(m->shown_lyric, sizeof(m->shown_lyric), "%s", t);
        lm_marquee_set(&m->lyric, m->shown_lyric);
    }
}

static void enter(lm_page_t *p)
{
    music_t *m = (music_t *)p;

    m->dir = 1;
    m->angle = 0;
    s_ms_reopen = false;
    m->shown_title[0] = '\0';
    m->shown_lyric[0] = '\0';
    MusicMgr_GetState(&m->st);
    lm_marquee_init(&m->title, LM_FONT_UI, "Music", 228);
    lm_marquee_init(&m->lyric, LM_FONT_UI, "", 228);
    sync_title(m);

    lm_spring_init(&m->spin, LM_MOTION_PLATTER, 0, 100);
    lm_spring_init(&m->morph, LM_MOTION_TOGGLE, 0, 8);
    lm_spring_init(&m->slide, LM_MOTION_CAROUSEL, 0, 40);
    for (int i = 0; i < 3; i++) lm_spring_init(&m->flash[i], LM_MOTION_PRESS, 0, 4);
    for (int i = 0; i < NB; i++)
    {
        lm_spring_init(&m->bars[i], LM_MOTION_VU_ATTACK, 0, 16);
        m->peaks[i] = m->peak_v[i] = 0;
    }
    m->probe_s = &m->morph;
    m->probe_l = "play/pause morph  toggle";
}

/* MP3 软解音量步进（与设置面板的 2% 步进一致） */
#define MUSIC_VOLUME_STEP 2

static void volume_step(lm_ui_t *ui, int delta)
{
    int32_t v = lm_setting(ui, S_VOLUME) + delta;

    if (v < 0) v = 0;
    if (v > 100) v = 100;
    v &= ~1;                    /* 对齐到 2 的步进（兼容旧版遗留的奇数音量值） */
    lm_setting_set(ui, S_VOLUME, v);
    lm_haptic(ui);
    {
        char msg[32];
        snprintf(msg, sizeof(msg), "%s %d%%",
                 app_i18n((delta >= 0) ? "Volume +" : "Volume -"), (int)v);
        lm_toast(ui, msg, LM_ICON_INFO);
    }
}

static bool key(lm_page_t *p, lm_event_t e)
{
    music_t *m = (music_t *)p;

    /* 长按中键：弹出 Music 设置面板（音源/音量/播放模式/播放全部/重建索引） */
    if ((e.key == LM_KEY_OK) && (e.kind == LM_LONG))
    {
        music_settings_open(p->ui);
        return true;
    }

    /* 蓝牙外部音源：内部软解已停止，屏蔽播放/切歌按键（BACK 返回主页仍可用） */
    if (AudioSource_IsBt())
    {
        if (((e.key == LM_KEY_OK) && (e.kind == LM_PRESS)) ||
            (((e.key == LM_KEY_PREV) || (e.key == LM_KEY_NEXT)) && lm_ev_step(e)))
        {
            return true;
        }
        return false;
    }

    if (e.key == LM_KEY_OK && e.kind == LM_PRESS)
    {
        MusicMgr_Toggle();
        lm_spring_poke(&m->flash[1], 1.f);
        m->probe_s = &m->morph;
        m->probe_l = "play/pause morph  toggle";
        /* 播放 / 暂停 / 无曲目 弹窗提示 */
        {
            MusicState_t st;
            MusicMgr_GetState(&st);
            if (st.playing && st.paused)
            {
                lm_toast(p->ui, "Pause", LM_ICON_INFO);
            }
            else if (st.playing)
            {
                lm_toast(p->ui, "Play", LM_ICON_CHECK);
            }
            else
            {
                lm_toast(p->ui, "No music - rebuild index", LM_ICON_INFO);
            }
        }
        return true;
    }
    if (e.key == LM_KEY_PREV || e.key == LM_KEY_NEXT)
    {
        /* 长按上下键调 MP3 音量：一次长按只调一档，连发事件忽略，避免连续跳变 */
        if (e.kind == LM_LONG)
        {
            volume_step(p->ui, (e.key == LM_KEY_NEXT) ? MUSIC_VOLUME_STEP : -MUSIC_VOLUME_STEP);
            return true;
        }
        if (e.kind == LM_REPEAT)
        {
            return true;
        }
        if (e.kind == LM_PRESS)
        {
            int d = (e.key == LM_KEY_PREV) ? -1 : 1;

            if (e.key == LM_KEY_PREV)
            {
                MusicMgr_Prev();
                lm_toast(p->ui, "Previous", LM_ICON_INFO);
            }
            else
            {
                MusicMgr_Next();
                lm_toast(p->ui, "Next", LM_ICON_INFO);
            }
            m->dir = d;
            lm_spring_snap(&m->slide, 1.f);
            lm_spring_set(&m->slide, 0.f);
            lm_spring_kick(&m->spin, (float)d * 6.f);
            lm_spring_poke(&m->flash[d < 0 ? 0 : 2], 1.f);
            m->probe_s = &m->slide;
            m->probe_l = "title slide  carousel";
            return true;
        }
    }
    return false;
}

static void update(lm_page_t *p, float dt)
{
    music_t *m = (music_t *)p;
    bool active;
    bool bt = AudioSource_IsBt();
    bool bt_on = bt && SysState_BtMusicOn();    /* 蓝牙播放状态以 MUSIC_ON 引脚为准 */

    MusicMgr_GetState(&m->st);
    sync_title(m);
    sync_lyric(m, bt);
    active = is_active(m, bt, bt_on);

    lm_spring_set(&m->spin, active ? 1.2f : 0.f);
    lm_spring_update(&m->spin, dt);
    m->angle += m->spin.value * dt * LM_TAU * 0.55f;
    if (m->angle > 1000.f) m->angle -= LM_TAU * 150.f;

    /* 播放/暂停图标：蓝牙输入同样跟随 MUSIC_ON（高 = 播放中显示暂停图标，低 = 暂停显示播放图标） */
    lm_spring_set(&m->morph, (bt ? bt_on : (m->st.playing && !m->st.paused)) ? 1.f : 0.f);
    lm_spring_update(&m->morph, dt);
    lm_spring_update(&m->slide, dt);
    lm_marquee_update(&m->title, dt);
    lm_marquee_update(&m->lyric, dt);
    for (int i = 0; i < 3; i++) lm_spring_update(&m->flash[i], dt);

    /* 频谱柱：直接读取 FFT 结果（MP3 解码 PCM 或蓝牙 I2S3 输入），
     * 无有效数据源时目标值归零，由弹簧平滑落回基线。
     * 与参考工程一致：前 5 列（低频）按 2/3 衰减，突出中高频。 */
    {
        uint8_t fb[MUSIC_FFT_BAR_COUNT];
        /* 蓝牙暂停时 MUSIC_ON 为低，即使 I2S3 仍有残留数据也让柱状图平滑落回基线 */
        bool fft_on = MusicFFT_IsActive() && (!bt || bt_on);

        if (fft_on)
        {
            MusicFFT_GetBars(fb);
        }
        for (int i = 0; i < NB; i++)
        {
            float v = 0.f;
            if (fft_on)
            {
                v = (float)fb[i] / (float)MUSIC_FFT_BAR_MAX;
                if (i < 5)
                {
                    v *= 0.6667f;
                }
            }
            lm_spring_set(&m->bars[i], lm_clampf(v, 0.f, 1.f));
        }
    }
    for (int i = 0; i < NB; i++)
    {
        lm_spring_t *b = &m->bars[i];
        lm_spring_motion(b, b->target > b->value ? LM_MOTION_VU_ATTACK : LM_MOTION_VU_RELEASE);
        lm_spring_update(b, dt);
        float v = lm_maxf(0, b->value);
        if (v >= m->peaks[i]) { m->peaks[i] = v; m->peak_v[i] = 0; }
        else { m->peak_v[i] += dt * 2.2f; m->peaks[i] = lm_maxf(v, m->peaks[i] - m->peak_v[i] * dt); }
    }
}

static void disc(music_t *m, lm_gfx_t *g, float cx, float cy, float r)
{
    lm_disc(g, cx, cy, r);
    lm_gfx_mode(g, LM_CLEAR);
    lm_ring(g, cx, cy, r - 1.5f, 1);
    lm_ring(g, cx, cy, r - 3.5f, 1);
    lm_ring(g, cx, cy, r - 6, 1);
    for (int k = 0; k < 2; k++)
    {
        float a = m->angle + (float)k * LM_PI;
        for (int j = 0; j < 3; j++)
        {
            float aa = a + (float)(j - 1) * 0.12f;
            lm_line(g, cx + lm_sinf(aa) * r * 0.42f, cy - lm_cosf(aa) * r * 0.42f,
                    cx + lm_sinf(aa) * (r - 2.5f), cy - lm_cosf(aa) * (r - 2.5f));
        }
    }
    lm_disc(g, cx, cy, r * 0.34f);
    lm_gfx_mode(g, LM_SET);
    lm_ring(g, cx, cy, r * 0.34f, 1);
    lm_disc(g, cx, cy, 1.2f);
    lm_disc(g, cx + lm_sinf(m->angle) * r * 0.2f, cy - lm_cosf(m->angle) * r * 0.2f, 0.9f);
}

static void play_pause(lm_gfx_t *g, float cx, float cy, float mo, float flash)
{
    float s = 1 + 0.25f * flash, h = 10.f * s, k = lm_clampf(mo, -0.2f, 1.2f);
    float l[8] = { cx - 7.f * s, cy - h, lm_lerpf(cx + 0.5f, cx - 2.f * s, k), lm_lerpf(cy - h / 2, cy - h, k),
                   lm_lerpf(cx + 0.5f, cx - 2.f * s, k), lm_lerpf(cy + h / 2, cy + h, k), cx - 7.f * s, cy + h };
    float r[8] = { lm_lerpf(cx - 0.5f, cx + 2.f * s, k), lm_lerpf(cy - h / 2, cy - h, k),
                   lm_lerpf(cx + 9.f * s, cx + 7.f * s, k), lm_lerpf(cy, cy - h, k),
                   lm_lerpf(cx + 9.f * s, cx + 7.f * s, k), lm_lerpf(cy, cy + h, k),
                   lm_lerpf(cx - 0.5f, cx + 2.f * s, k), lm_lerpf(cy + h / 2, cy + h, k) };
    lm_poly(g, l, 4);
    lm_poly(g, r, 4);
}

static void skip(lm_gfx_t *g, float cx, float cy, float d, float flash)
{
    float s = 1 + 0.35f * flash, dx = d * 3.f * flash;
    for (int k = 0; k < 2; k++)
    {
        float ox = cx + dx + d * ((float)k * 6.f - 3.f) * s;
        float t[6] = { ox - d * 3.f * s, cy - 5.f * s, ox + d * 4.f * s, cy, ox - d * 3.f * s, cy + 5.f * s };
        lm_poly(g, t, 3);
    }
}

static void fmt_time(uint32_t ms, char *out, size_t n)
{
    uint32_t sec = ms / 1000U;
    snprintf(out, n, "%lu:%02lu", (unsigned long)(sec / 60U), (unsigned long)(sec % 60U));
}

static void render(lm_page_t *p, lm_gfx_t *g)
{
    music_t *m = (music_t *)p;
    const MusicState_t *st = &m->st;
    const float cx = 74, cy = 70, r = 44;
    bool bt = AudioSource_IsBt();

    /* 顶部状态条：时间 / 温度 / 电池 */
    app_status_bar(p->ui, g, 0.f);

    disc(m, g, cx, cy, r);
    skip(g, cx - 32, 140, -1, m->flash[0].value);
    play_pause(g, cx, 140, m->morph.value, m->flash[1].value);
    skip(g, cx + 32, 140, 1, m->flash[2].value);

    /* 歌名（与歌词同字号：UI），左右切歌带滑动 */
    const float rx = 146;
    float sl = m->slide.value;
    lm_gfx_clip_push(g, rx, 3, LM_W - rx - 8, 17);
    lm_gfx_off_push(g, sl * 80.f * (float)m->dir, 0);
    lm_marquee_draw(&m->title, g, rx, 5);
    lm_gfx_off_pop(g);
    lm_gfx_clip_pop(g);

    /* 歌词行（与歌名同字号 UI，下移留出间距，过长自动滚动） */
    lm_marquee_draw(&m->lyric, g, rx, 28);

    /* 状态行：蓝牙输入 / 错误 / 缓冲 / 无曲目（播放模式改为右上方图标） */
    lm_font(g, LM_FONT_TINY);
    {
        const char *line = NULL;
        if (bt)
        {
            line = "BLUETOOTH INPUT";
        }
        else if (st->error)
        {
            line = "PLAYBACK ERROR";
        }
        else if (st->buffering)
        {
            line = "BUFFERING...";
        }
        else if (st->playlist_count == 0U)
        {
            line = "NO TRACKS - REBUILD INDEX";
        }
        if (line != NULL)
        {
            lm_gfx_clip_push(g, rx, 47, LM_W - rx - 10, 13);
            lm_text(g, rx, 48, line);
            lm_gfx_clip_pop(g);
        }
    }

    /* 播放模式图标：频谱条上方靠右，与暂停键同尺寸 */
    mode_icon(g, st->play_mode, (float)LM_W - 24.f, 60.f);

    const float base = 122, maxh = 44;
    const float pitch = 7.f, bw = 5.f;
    const float x0 = rx + ((LM_W - rx - 8.f) - (pitch * (float)NB - (pitch - bw))) * 0.5f;
    for (int i = 0; i < NB; i++)
    {
        int h = lm_roundi(lm_clampf(m->bars[i].value, 0, 1.1f) * maxh);
        float x = x0 + (float)i * pitch;
        if (h > 0) lm_box(g, x, base - (float)h, bw, (float)h);
        lm_hline(g, x, base - (float)lm_roundi(m->peaks[i] * maxh) - 3, bw);
    }

    const float py = 140;
    lm_hline(g, rx, py + 2, LM_W - rx - 14);
    if (!bt)
    {
        float ratio = 0.f;
        if (st->duration_ms > 0U)
        {
            ratio = (float)st->position_ms / (float)st->duration_ms;
            ratio = lm_clampf(ratio, 0.f, 1.f);
        }
        float px = rx + (LM_W - rx - 14) * ratio;
        lm_box(g, rx, py, px - rx, 5);
        lm_disc(g, px, py + 2, 4.f);
    }
    {
        char b[16];
        lm_font(g, LM_FONT_TINY);
        if (bt)
        {
            lm_text(g, rx, 150, "EXTERNAL INPUT");
            lm_text_right(g, LM_W - 12, 150, "BT");
        }
        else
        {
            /* 左：已播放时长 */
            fmt_time(st->position_ms, b, sizeof(b));
            lm_text(g, rx, 150, b);
            /* 中：当前第几首 / 总数 */
            if (st->playlist_count > 0U)
            {
                char cnt[16];
                snprintf(cnt, sizeof(cnt), "%lu/%lu",
                         (unsigned long)(st->current_index + 1U),
                         (unsigned long)st->playlist_count);
                lm_text_center(g, rx + ((float)LM_W - 12.f - rx) * 0.5f, 150, cnt);
            }
            /* 右：歌曲总时长（未就绪时显示 --:--） */
            if (st->duration_ms > 0U)
            {
                fmt_time(st->duration_ms, b, sizeof(b));
            }
            else
            {
                snprintf(b, sizeof(b), "--:--");
            }
            lm_text_right(g, LM_W - 12, 150, b);
        }
    }
}

static const lm_spring_t *probe(lm_page_t *p, const char **label)
{
    music_t *m = (music_t *)p;
    *label = m->probe_l;
    return m->probe_s;
}

static const lm_page_ops_t OPS = { enter, music_resume, 0, key, update, render, 0, probe };
static music_t s_music = { { &OPS, "Music", 0, 0 } };

lm_page_t *app_music(void) { return &s_music.base; }
