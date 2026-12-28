/*
 * 开机动画（384x168 单色反射屏）—— 黑胶唱片机主题，与音乐播放页视觉语言一致。
 *
 * 时间轴（动画秒，APP_BOOT_SPEED 缩放）：
 *   0.00 ~ 0.55  满屏黑场快速抖动溶解（开机闪光）
 *   0.18 ~ 0.80  黑胶唱片弹性放大入场并持续旋转（沟槽 + 旋转反光弧）
 *   0.50 ~ ...   唱片外圈声波涟漪，唱针落下时扩散冲击波
 *   0.55 ~ 1.30  "HIFI" 字母自下而上逐字弹出
 *   0.80 ~ 1.20  右侧均衡器条逐条生长，随后随节拍律动 + 峰值保持线
 *   1.00 ~ 1.50  三线扫出下划线；1.20 ~ 1.80 副标题打字机
 *   1.62 ~ 2.02  字标斜向高光扫过
 *   1.68 ~ 2.30  唱臂从停靠位摆向唱片外圈
 *   2.30         唱针落下：涟漪冲击波 + 均衡器幅度瞬间拉满
 *   3.10         淡出直接进入 Music 页面（任意键可跳过）
 */
#include <string.h>

#include "apps.h"
#include "app_i18n.h"
#include "lm_fonts.h"
#include "lm_math.h"

#ifndef APP_BOOT_SPEED
#define APP_BOOT_SPEED 0.85f
#endif
#define DONE_AT     3.10f
#define DROP_AT     2.30f

#define DISC_CX     94.f
#define DISC_CY     84.f
#define DISC_R      54.f
#define PANEL_X     166.f
#define RIGHT_CX    268.5f
#define BAR_X0      170.f
#define BAR_N       13
#define BAR_PITCH   15.5f
#define BAR_W       11.f
#define BAR_BASE    152.f
#define BAR_MAXH    40.f

static const char WORD[] = "HIFI";

typedef struct { lm_page_t base; bool handed; } boot_t;

static void hand_off(lm_page_t *p)
{
    boot_t *b = (boot_t *)p;
    if (b->handed) return;
    b->handed = true;
    /* 根页面置为主页（不播放主页入场动画），再把 Music 压栈进入：
     * 这样开机直接停在 Music，按 BACK 又能回到主页。 */
    lm_replace(p->ui, app_home(false), LM_TR_NONE);
    lm_push(p->ui, app_music(), LM_TR_FADE);
}

static void enter(lm_page_t *p) { ((boot_t *)p)->handed = false; }

/* 时间轴驱动：即使画面暂时静止也要保持 10ms 帧率，直到完成切换。
 * （LUMEN 的 lm_ui_idle 会因此返回 false，UI 任务不会长休眠。） */
static bool busy(lm_page_t *p) { return !((boot_t *)p)->handed; }

static bool key(lm_page_t *p, lm_event_t e)
{
    if (e.kind == LM_PRESS) hand_off(p);    /* 任意键跳过开机动画 */
    return true;
}

static void update(lm_page_t *p, float dt)
{
    (void)dt;
    if (p->age * APP_BOOT_SPEED >= DONE_AT) hand_off(p);
}

/* ---------------------------------------------------------------- 绘制辅助 */

static float bar_level(float tt, int i)
{
    float v = 0.46f
            + 0.27f * lm_sinf(tt * 7.3f + (float)i * 1.9f)
            + 0.19f * lm_sinf(tt * 11.7f - (float)i * 2.3f)
            + 0.11f * lm_sinf(tt * 3.7f + (float)i * 0.6f);
    return lm_clampf(v, 0.08f, 1.f);
}

static void draw_ripples(lm_gfx_t *g, float t)
{
    /* 持续声波涟漪（离唱片外沿向外扩散、抖动渐隐） */
    if (t > 0.50f)
    {
        for (int k = 0; k < 2; k++)
        {
            float ph = (t - 0.50f) * 0.85f + (float)k * 0.5f;
            ph -= (float)(int)ph;
            lm_gfx_alpha(g, (1.f - ph) * 0.62f);
            lm_ring(g, DISC_CX, DISC_CY, DISC_R - 2.f + ph * 26.f, 1.f);
            lm_gfx_alpha(g, 1.f);
        }
    }
    /* 唱针落下瞬间的双层冲击波 */
    for (int k = 0; k < 2; k++)
    {
        float b = (t - DROP_AT - 0.12f * (float)k) / 0.62f;
        if (b > 0.f && b < 1.f)
        {
            float fade = 1.f - b;
            lm_gfx_alpha(g, fade * fade * 0.9f);
            lm_ring(g, DISC_CX, DISC_CY, DISC_R - 2.f + b * 40.f, 1.f);
            lm_gfx_alpha(g, 1.f);
        }
    }
}

static void draw_vinyl(lm_gfx_t *g, float cx, float cy, float r, float angle)
{
    if (r <= 2.f) return;

    lm_disc(g, cx, cy, r);

    lm_gfx_mode(g, LM_CLEAR);
    /* 静态沟槽纹理 */
    lm_ring(g, cx, cy, r * 0.93f, 1.f);
    lm_ring(g, cx, cy, r * 0.80f, 1.f);
    lm_ring(g, cx, cy, r * 0.67f, 1.f);
    lm_ring(g, cx, cy, r * 0.54f, 1.f);
    /* 随唱片旋转的三段反光弧，营造转动感 */
    lm_arc(g, cx, cy, r * 0.86f, angle, angle + 0.55f, 2.2f);
    lm_arc(g, cx, cy, r * 0.70f, angle + 2.30f, angle + 2.75f, 2.0f);
    lm_arc(g, cx, cy, r * 0.58f, angle + 4.10f, angle + 4.45f, 1.6f);
    /* 白色唱片标圆盘 */
    lm_disc(g, cx, cy, r * 0.36f);

    lm_gfx_mode(g, LM_SET);
    lm_ring(g, cx, cy, r * 0.36f, 1.f);
    if (r > 26.f)
    {
        /* 唱片标中央的小音符徽标 */
        lm_disc(g, cx - 3.2f, cy + 5.0f, 3.2f);
        lm_capsule(g, cx - 0.4f, cy + 4.5f, cx - 0.4f, cy - 8.0f, 1.8f);
        lm_capsule(g, cx - 0.4f, cy - 8.0f, cx + 5.6f, cy - 3.4f, 2.2f);
        lm_capsule(g, cx - 0.4f, cy - 3.6f, cx + 5.0f, cy + 0.4f, 1.6f);
    }
}

static void draw_tonearm(lm_gfx_t *g, float t)
{
    const float px = 22.f, py = 34.f, len = 94.f;
    const float a_rest = 1.50f, a_play = 0.17f;

    float u = lm_curve(LM_CURVE_INOUT, (t - (DROP_AT - 0.62f)) / 0.62f);
    float a = lm_lerpf(a_rest, a_play, u);
    if (t > DROP_AT)
    {
        /* 唱针接触唱片后的轻微回弹 */
        float s = t - DROP_AT;
        a += 0.04f * lm_sinf(s * 42.f) * lm_clamp01(1.f - s / 0.22f);
    }

    float ca = lm_cosf(a), sa = lm_sinf(a);
    float ex = px + ca * len, ey = py + sa * len;

    /* 配重（枢轴另一侧） */
    lm_capsule(g, px - ca * 15.f, py - sa * 15.f, px, py, 5.f);
    /* 唱臂杆先描白边再画黑芯：压到黑色唱片上时仍然清晰可见 */
    lm_gfx_mode(g, LM_CLEAR);
    lm_capsule(g, px, py, ex, ey, 7.5f);
    lm_disc(g, ex, ey, 7.0f);
    lm_gfx_mode(g, LM_SET);
    lm_capsule(g, px, py, ex, ey, 3.f);
    lm_disc(g, ex, ey, 4.6f);
    /* 枢轴 */
    lm_disc(g, px, py, 5.f);
    lm_gfx_mode(g, LM_CLEAR);
    lm_disc(g, ex, ey, 1.6f);
    lm_disc(g, px, py, 2.0f);
    lm_gfx_mode(g, LM_SET);
}

static void draw_bars(lm_gfx_t *g, float t)
{
    /* 唱针未落下前只做低幅摆动，落下后拉满并带轻微过冲 */
    float amp = 0.30f + 0.80f * lm_curve(LM_CURVE_OVERSHOOT, (t - DROP_AT + 0.04f) / 0.34f);
    amp = lm_clampf(amp, 0.28f, 1.12f);

    for (int i = 0; i < BAR_N; i++)
    {
        float grow = lm_curve(LM_CURVE_DECEL, (t - 0.80f - 0.035f * (float)i) / 0.42f);
        if (grow <= 0.01f) continue;

        float live = bar_level(t, i);
        float pk = live;
        pk = lm_maxf(pk, 0.95f * bar_level(t - 0.10f, i));
        pk = lm_maxf(pk, 0.86f * bar_level(t - 0.22f, i));

        float h = BAR_MAXH * amp * grow * live;
        float hp = BAR_MAXH * amp * grow * pk;
        float x = BAR_X0 + BAR_PITCH * (float)i;

        if (h > 0.5f) lm_box(g, x, BAR_BASE - h, BAR_W, h);
        if (hp > h + 3.f) lm_hline(g, x, BAR_BASE - hp - 3.f, BAR_W);
    }
}

static void render(lm_page_t *p, lm_gfx_t *g)
{
    float t = p->age * APP_BOOT_SPEED;

    /* 开机闪光：黑场快速抖动溶解，之后画面在残留抖动上逐渐浮现 */
    if (t < 0.55f)
    {
        lm_box(g, 0, 0, LM_W, LM_H);
        lm_buf_fade(g->target, lm_remap(t, 0.08f, 0.55f, 1.f, 0.f));
        if (t < 0.12f) return;
    }

    /* ---------------- 左区：黑胶唱片 + 声波 + 唱臂 ---------------- */
    lm_gfx_clip_push(g, 0, 0, PANEL_X, LM_H);
    draw_ripples(g, t);
    {
        float rp = lm_curve(LM_CURVE_OVERSHOOT, (t - 0.18f) / 0.62f);
        float ang = t * 1.1f + t * t * 0.9f;
        draw_vinyl(g, DISC_CX, DISC_CY, DISC_R * rp, ang);
    }
    if (t > DROP_AT - 0.62f) draw_tonearm(g, t);
    lm_gfx_clip_pop(g);

    /* ---------------- 右区：均衡器 + 字标 + 副标题 ---------------- */
    draw_bars(g, t);

    lm_font(g, LM_FONT_LOGO);
    int fh = lm_font_h(g);
    enum { WORD_N = (int)(sizeof(WORD) - 1) };
    int widths[WORD_N];
    int total = 0;
    for (int i = 0; i < WORD_N; i++)
    {
        widths[i] = lm_char_w(g, WORD[i]);
        total += widths[i];
    }
    const float base_y = 26.f;
    float x0 = RIGHT_CX - (float)total * 0.5f;
    char s[2] = { 0, 0 };
    float x = x0;

    lm_gfx_clip_push(g, PANEL_X + 2.f, base_y - 6.f, LM_W - PANEL_X - 4.f, (float)fh + 10.f);
    for (int i = 0; i < WORD_N; i++)
    {
        float q = lm_clamp01((t - 0.55f - 0.06f * (float)i) / 0.46f);
        if (q > 0.f)
        {
            float y = base_y + 30.f * (1.f - lm_curve(LM_CURVE_OVERSHOOT, q));
            y -= 3.f * lm_sinf(LM_PI * lm_clamp01((q - 0.75f) / 0.25f));
            s[0] = WORD[i];
            lm_text(g, x, y, s);
        }
        x += (float)widths[i];
    }
    lm_gfx_clip_pop(g);

    float ly = base_y + (float)fh + 7.f;
    float u = lm_curve(LM_CURVE_STANDARD, (t - 1.00f) / 0.50f);
    if (u > 0.f)
    {
        float lx = RIGHT_CX - (float)total * 0.5f * u;
        float lw = (float)total * u;
        lm_hline(g, lx, ly, lw);
        lm_hline(g, lx, ly + 1.f, lw);
        lm_hline(g, lx, ly + 2.f, lw);
    }

    if (t > 1.20f)
    {
        const char *sub = app_i18n("HI-FI MUSIC PLAYER");
        int sub_len = (int)strlen(sub);
        int nseq = 0;
        int reveal;
        int blen = 0;
        char buf[64];

        /* 按 UTF-8 码点逐字显现（中文每字 3 字节，不能按字节截断） */
        for (int i = 0; i < sub_len; )
        {
            unsigned char c = (unsigned char)sub[i];
            int step = (c < 0x80U) ? 1 : ((c & 0xE0U) == 0xC0U) ? 2 : ((c & 0xF0U) == 0xE0U) ? 3 : 4;

            i += step;
            nseq++;
        }
        lm_font(g, LM_FONT_TINY);
        reveal = (int)(lm_clamp01((t - 1.20f) / 0.55f) * (float)nseq);
        for (int i = 0; i < reveal; i++)
        {
            unsigned char c = (unsigned char)sub[blen];
            int step = (c < 0x80U) ? 1 : ((c & 0xE0U) == 0xC0U) ? 2 : ((c & 0xF0U) == 0xE0U) ? 3 : 4;

            if ((blen + step) >= (int)sizeof(buf))
            {
                break;
            }
            blen += step;
        }
        memcpy(buf, sub, (size_t)blen);
        buf[blen] = '\0';
        float sx = RIGHT_CX - (float)lm_text_w(g, sub) * 0.5f;
        float sy = ly + 12.f;
        int ex = lm_text(g, sx, sy, buf);
        if (((reveal < nseq) || ((int)(t * 4.f) % 2 == 0)) && t < 2.75f)
        {
            lm_box(g, (float)ex, sy, 4.f, (float)lm_font_h(g));
        }
    }

    /* 字标斜向高光：在字形区域开白色斜带扫过 */
    float sh = lm_clamp01((t - 1.62f) / 0.40f);
    if (sh > 0.f && sh < 1.f)
    {
        float cx = lm_lerpf(x0 - 18.f, x0 + (float)total + 18.f, lm_curve(LM_CURVE_INOUT, sh));
        lm_gfx_clip_push(g, x0 - 6.f, base_y, (float)total + 12.f, (float)fh);
        lm_gfx_mode(g, LM_CLEAR);
        for (int k = 0; k < 7; k++)
        {
            lm_line(g, cx + (float)k - 16.f, base_y + (float)fh,
                    cx + (float)k + 16.f, base_y);
        }
        lm_gfx_mode(g, LM_SET);
        lm_gfx_clip_pop(g);
    }
}

static const lm_page_ops_t OPS = { enter, 0, 0, key, update, render, 0, 0, busy };
static boot_t s_boot = { { &OPS, "Boot", 0, 0 }, false };

lm_page_t *app_boot(void) { return &s_boot.base; }
