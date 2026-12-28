/*
 * 长按 BACK 关机确认动画（384x168 单色反射屏）—— 黑胶唱片机主题，
 * 与开机动画、音乐播放页保持同一套视觉语言。
 *
 * 交互：
 *   任意界面长按 BACK（SW）500ms 后弹出全屏黑底关机动画；
 *   持续按住满 SHUTDOWN_HOLD_S（2.2s，含长按阈值共约 2.7s）进入提交阶段，
 *   短暂闪白后执行 Power_App_Off() 断电；
 *   未到时间松开按键 -> 进度快速回退并淡出，关闭动画恢复原页面。
 *
 * 画面：
 *   左侧黑胶唱片随进度减速停转（沟槽 + 旋转反光弧 + 唱片标音符），
 *   唱臂从播放位抬回停靠位，外圈声波向内收缩；
 *   右侧 "POWER OFF" 标题、提示文字、环形进度 + 电源符号、百分比；
 *   底部 13 条 VU 均衡器随进度坍塌归零。
 */
#include "app_shutdown.h"

#include <stdio.h>

#include "lm_fonts.h"
#include "lm_math.h"
#include "lm_overlay.h"
#include "log.h"
#include "power_app.h"

#define SHUTDOWN_HOLD_S     2.2f    /* 弹出动画后需持续按住的确认时长 */
#define SHUTDOWN_COMMIT_S   0.18f   /* 提交阶段：闪白停留后断电 */
#define SHUTDOWN_CANCEL_S   0.24f   /* 松开后进度回退 + 淡出时长 */

#define DISC_CX     88.f
#define DISC_CY     84.f
#define DISC_R      54.f
#define PANEL_X     166.f
#define RIGHT_CX    275.f
#define RING_CX     275.f
#define RING_CY     74.f
#define RING_R      30.f
#define BAR_X0      172.f
#define BAR_N       13
#define BAR_PITCH   15.5f
#define BAR_W       11.f
#define BAR_BASE    160.f
#define BAR_MAXH    22.f

typedef enum { SHUT_PH_HOLD, SHUT_PH_COMMIT, SHUT_PH_CANCEL } shut_phase_t;

typedef struct {
    lm_overlay_t base;
    shut_phase_t phase;
    float p;             /* 0..1 关机进度 */
    float angle;         /* 唱片旋转角 */
    float cancel_t;
    float cancel_from;
    float commit_t;
    bool  fired;
} shutdown_t;

static shutdown_t s_sd;
static bool s_active;

/* ---------------------------------------------------------------- 绘制辅助 */

static float bar_level(float t, int i)
{
    float v = 0.46f
            + 0.27f * lm_sinf(t * 7.3f + (float)i * 1.9f)
            + 0.19f * lm_sinf(t * 11.7f - (float)i * 2.3f)
            + 0.11f * lm_sinf(t * 3.7f + (float)i * 0.6f);
    return lm_clampf(v, 0.08f, 1.f);
}

static void draw_vinyl(lm_gfx_t *g, float cx, float cy, float r, float angle)
{
    if (r <= 2.f)
    {
        return;
    }

    lm_disc(g, cx, cy, r);

    lm_gfx_mode(g, LM_CLEAR);
    lm_ring(g, cx, cy, r * 0.93f, 1.f);
    lm_ring(g, cx, cy, r * 0.80f, 1.f);
    lm_ring(g, cx, cy, r * 0.67f, 1.f);
    lm_ring(g, cx, cy, r * 0.54f, 1.f);
    lm_arc(g, cx, cy, r * 0.86f, angle, angle + 0.55f, 2.2f);
    lm_arc(g, cx, cy, r * 0.70f, angle + 2.30f, angle + 2.75f, 2.0f);
    lm_arc(g, cx, cy, r * 0.58f, angle + 4.10f, angle + 4.45f, 1.6f);
    lm_disc(g, cx, cy, r * 0.36f);

    lm_gfx_mode(g, LM_SET);
    lm_ring(g, cx, cy, r * 0.36f, 1.f);
    if (r > 26.f)
    {
        lm_disc(g, cx - 3.2f, cy + 5.0f, 3.2f);
        lm_capsule(g, cx - 0.4f, cy + 4.5f, cx - 0.4f, cy - 8.0f, 1.8f);
        lm_capsule(g, cx - 0.4f, cy - 8.0f, cx + 5.6f, cy - 3.4f, 2.2f);
        lm_capsule(g, cx - 0.4f, cy - 3.6f, cx + 5.0f, cy + 0.4f, 1.6f);
    }
}

static void draw_tonearm(lm_gfx_t *g, float p)
{
    const float px = 22.f, py = 34.f, len = 94.f;
    const float a_play = 0.17f, a_rest = 1.50f;

    /* 进度越大唱臂越靠近停靠位，末尾带一点抬起过冲 */
    float u = lm_curve(LM_CURVE_INOUT, lm_clamp01(p * 1.04f));
    float a = lm_lerpf(a_play, a_rest, u);
    if (p > 0.86f)
    {
        float s = lm_clamp01((p - 0.86f) / 0.14f);
        a += 0.03f * lm_sinf(s * 26.f) * (1.f - s);
    }

    float ca = lm_cosf(a), sa = lm_sinf(a);
    float ex = px + ca * len, ey = py + sa * len;

    lm_capsule(g, px - ca * 15.f, py - sa * 15.f, px, py, 5.f);
    lm_gfx_mode(g, LM_CLEAR);
    lm_capsule(g, px, py, ex, ey, 7.5f);
    lm_disc(g, ex, ey, 7.0f);
    lm_gfx_mode(g, LM_SET);
    lm_capsule(g, px, py, ex, ey, 3.f);
    lm_disc(g, ex, ey, 4.6f);
    lm_disc(g, px, py, 5.f);
    lm_gfx_mode(g, LM_CLEAR);
    lm_disc(g, ex, ey, 1.6f);
    lm_disc(g, px, py, 2.0f);
    lm_gfx_mode(g, LM_SET);
}

static void draw_bars(lm_gfx_t *g, float t, float p)
{
    /* 进度越大均衡器越坍塌，全部归零 */
    float energy = 1.f - lm_curve(LM_CURVE_INOUT, lm_clamp01(p));
    float grow = lm_clamp01(t / 0.22f);
    if (energy <= 0.01f)
    {
        return;
    }

    for (int i = 0; i < BAR_N; i++)
    {
        float live = bar_level(t, i);
        float h = BAR_MAXH * energy * grow * live;
        float x = BAR_X0 + BAR_PITCH * (float)i;
        if (h > 0.5f)
        {
            lm_box(g, x, BAR_BASE - h, BAR_W, h);
        }
    }
}

static void draw_ring(lm_gfx_t *g, const shutdown_t *s)
{
    float p = lm_clamp01(s->p);

    /* 外圈缓慢旋转的装饰弧 */
    lm_gfx_alpha(g, 0.55f);
    lm_arc(g, RING_CX, RING_CY, RING_R + 6.f, s->angle * 0.6f, s->angle * 0.6f + 0.55f, 1.5f);
    lm_arc(g, RING_CX, RING_CY, RING_R + 6.f, s->angle * 0.6f + LM_PI, s->angle * 0.6f + LM_PI + 0.55f, 1.5f);
    lm_gfx_alpha(g, 1.f);

    /* 轨道 + 进度弧（从 12 点方向顺时针） */
    lm_ring(g, RING_CX, RING_CY, RING_R, 1.f);
    if (p > 0.002f)
    {
        lm_arc(g, RING_CX, RING_CY, RING_R, 0.f, LM_TAU * p, 4.5f);
    }

    /* 中央电源符号：顶部开口圆弧 + 竖线 */
    lm_arc(g, RING_CX, RING_CY, 9.5f, 0.62f, LM_TAU - 0.62f, 3.f);
    lm_capsule(g, RING_CX, RING_CY - 12.f, RING_CX, RING_CY - 1.f, 3.f);
}

/* ---------------------------------------------------------------- overlay 回调 */

static void shutdown_key(lm_overlay_t *o, lm_event_t e)
{
    shutdown_t *s = (shutdown_t *)o;

    if ((e.key == LM_KEY_BACK) && (e.kind == LM_RELEASE))
    {
        if (s->phase == SHUT_PH_HOLD)
        {
            s->phase = SHUT_PH_CANCEL;
            s->cancel_t = 0.f;
            s->cancel_from = s->p;
            log_printf("[PWR] shutdown canceled\r\n");
        }
    }
}

static void shutdown_update(lm_overlay_t *o, float dt)
{
    shutdown_t *s = (shutdown_t *)o;
    float spin;

    if (dt < 0.f)
    {
        dt = 0.f;
    }
    if (dt > 0.05f)
    {
        dt = 0.05f;
    }

    switch (s->phase)
    {
    case SHUT_PH_HOLD:
        s->p = lm_clamp01(o->age / SHUTDOWN_HOLD_S);
        if (o->age >= SHUTDOWN_HOLD_S)
        {
            s->p = 1.f;
            s->phase = SHUT_PH_COMMIT;
            s->commit_t = 0.f;
        }
        spin = 0.05f + 1.55f * (1.f - s->p) * (1.f - s->p);
        break;

    case SHUT_PH_COMMIT:
        s->p = 1.f;
        s->commit_t += dt;
        spin = 0.f;
        if (!s->fired && (s->commit_t >= SHUTDOWN_COMMIT_S))
        {
            s->fired = true;
            s_active = false;
            o->dead = true;
            Power_App_Off();
        }
        break;

    case SHUT_PH_CANCEL:
    default:
        s->cancel_t += dt;
        {
            float u = lm_clamp01(s->cancel_t / SHUTDOWN_CANCEL_S);
            s->p = s->cancel_from * (1.f - lm_curve(LM_CURVE_STANDARD, u));
            if (u >= 1.f)
            {
                s->p = 0.f;
                s_active = false;
                o->dead = true;
            }
        }
        spin = 0.05f + 1.55f * (1.f - s->p) * (1.f - s->p);
        break;
    }

    s->angle += spin * dt * LM_TAU * 0.55f;
    if (s->angle > LM_TAU * 200.f)
    {
        s->angle -= LM_TAU * 200.f;
    }
}

static void shutdown_render(lm_overlay_t *o, lm_gfx_t *g)
{
    shutdown_t *s = (shutdown_t *)o;
    float p = lm_clamp01(s->p);
    float t = o->age;
    const char *status;

    /* 全屏黑底：盖住原页面，形成独立的关机动画画面 */
    lm_gfx_mode(g, LM_CLEAR);
    lm_box(g, 0.f, 0.f, (float)LM_W, (float)LM_H);
    lm_gfx_mode(g, LM_SET);

    /* ---------------- 左区：黑胶唱片 + 声波 + 唱臂 ---------------- */
    lm_gfx_clip_push(g, 0.f, 0.f, PANEL_X, (float)LM_H);

    /* 随进度向内收缩的声波环 */
    if (p > 0.04f)
    {
        for (int k = 0; k < 2; k++)
        {
            float ph = p * 1.5f + (float)k * 0.5f;
            ph -= (float)(int)ph;
            lm_gfx_alpha(g, 0.20f + 0.45f * ph);
            lm_ring(g, DISC_CX, DISC_CY, DISC_R - 3.f + 20.f * (1.f - ph), 1.f);
            lm_gfx_alpha(g, 1.f);
        }
    }

    draw_vinyl(g, DISC_CX, DISC_CY, DISC_R * (1.f - 0.10f * p * p), s->angle);
    draw_tonearm(g, p);
    lm_gfx_clip_pop(g);

    /* ---------------- 右区：均衡器 + 标题 + 环形进度 ---------------- */
    draw_bars(g, t, p);

    lm_font(g, LM_FONT_UI);
    lm_text_center(g, RIGHT_CX, 6.f, "POWER OFF");

    lm_font(g, LM_FONT_TINY);
    if (s->phase == SHUT_PH_CANCEL)
    {
        status = "CANCELING";
    }
    else if (s->phase == SHUT_PH_COMMIT)
    {
        status = "POWERING OFF";
    }
    else
    {
        status = "HOLD TO SHUT DOWN";
    }
    lm_text_center(g, RIGHT_CX, 24.f, status);

    draw_ring(g, s);

    {
        char buf[8];
        int pct = lm_roundi(p * 100.f);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        snprintf(buf, sizeof(buf), "%d%%", pct);
        lm_font(g, LM_FONT_MID);
        lm_text_center(g, RIGHT_CX, 110.f, buf);
    }

    /* 取消：整幅画面抖动淡出；提交：最后 80ms 全屏反相闪白 */
    if (s->phase == SHUT_PH_CANCEL)
    {
        float u = lm_clamp01(s->cancel_t / SHUTDOWN_CANCEL_S);
        lm_buf_fade(g->target, (1.f - u) * (1.f - u));
    }
    else if ((s->phase == SHUT_PH_COMMIT) && (s->commit_t > (SHUTDOWN_COMMIT_S - 0.08f)))
    {
        lm_buf_xor_all(g->target);
    }

    lm_gfx_alpha(g, 1.f);
}

static const lm_overlay_ops_t SHUTDOWN_OPS = {
    shutdown_key,
    shutdown_update,
    shutdown_render,
    0,
    0
};

/* ---------------------------------------------------------------- 对外接口 */

void Shutdown_Overlay_Start(lm_ui_t *ui)
{
    shutdown_t *s = &s_sd;

    if ((ui == NULL) || s_active)
    {
        return;
    }

    s->base.ops = &SHUTDOWN_OPS;
    s->base.ui = ui;
    s->base.modal = true;
    s->base.closing = false;
    s->base.dead = false;
    s->base.age = 0.f;
    s->phase = SHUT_PH_HOLD;
    s->p = 0.f;
    s->angle = 0.f;
    s->cancel_t = 0.f;
    s->cancel_from = 0.f;
    s->commit_t = 0.f;
    s->fired = false;

    lm_show(ui, &s->base);
    s_active = true;
    log_printf("[PWR] shutdown hold start\r\n");
}

bool Shutdown_Overlay_IsActive(void)
{
    return s_active;
}
