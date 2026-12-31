#include "sensors_app.h"

#include <string.h>

#include "i2c.h"
#include "FreeRTOS.h"
#include "task.h"
/*
 * 传感器应用层。
 * 当前只封装运动模块的初始化和双缓冲刷新，方便上层直接读稳定数据。
 */

static int32_t generic_i2c_write(void *handle, uint8_t reg, const uint8_t *data, uint16_t len)
{
    generic_i2c_t *dev = (generic_i2c_t *)handle;
    HAL_StatusTypeDef status = I2C_Mem_Write(dev->bus, dev->dev_addr, reg,
                                             (uint8_t *)data, len);

    return status;
}

static int32_t generic_i2c_read(void *handle, uint8_t reg, uint8_t *data, uint16_t len)
{
    generic_i2c_t *dev = (generic_i2c_t *)handle;
    HAL_StatusTypeDef status = I2C_Mem_Read(dev->bus, dev->dev_addr, reg, data, len);

    return status;
}
/* =========================================================
 * SHT40 专用（COMMAND MODE）
 * ========================================================= */
static int32_t sht40_write_cmd(generic_i2c_t *dev, uint8_t cmd)
{
    HAL_StatusTypeDef status = I2C_Write(dev->bus,
                                         dev->dev_addr,
                                         &cmd,
                                         1);

    return status;
}

static int32_t sht40_read_data(generic_i2c_t *dev,
                                uint8_t *buf,
                                uint16_t len)
{
    HAL_StatusTypeDef status = I2C_Read(dev->bus,
                                        dev->dev_addr,
                                        buf,
                                        len);

    return status;
}
/* STM32F407 当前仅启用 I2C1（PB6/PB7），传感器共用 i2c_bus_1。 */
I2C_Bus_t i2c_bus_1 = {.hi2c = &hi2c1};

static generic_i2c_t dev_lis3dh = {
    .bus = &i2c_bus_1,
    .dev_addr = LIS3DH_ADDR,
};

static generic_i2c_t dev_max17048 = {
    .bus = &i2c_bus_1,
    .dev_addr = MAX17048_ADDR,
};

static generic_i2c_t dev_sht40 = {
    .bus = &i2c_bus_1,
    .dev_addr = SHT40_ADDR,
};

motion_module_t g_sensors_motion = {0};
battery_module_t g_sensors_battery;
env_module_t g_sensors_environment;

/* =========================================================
 * 电池电量滤波状态（仅 AppDataTask 1Hz 调用 Update_Battery 更新）
 *
 * 为什么需要滤波：
 *   - MAX17048 的 VCELL 是瞬时采样，播放/按键等电流变化会造成 20~50mV 压降，
 *     按电压查表（约 0.15%/mV）会直接跳变 3~8%；
 *   - MAX17048 的 SOC 寄存器由芯片内部 ModelGauge 连续跟踪（250ms 采样、
 *     对负载/温度做补偿），比瞬时 VCELL 平滑准确，作为显示主来源；
 *   - SOC 的原生 0% 基准约 3.0V，与项目"3.55V 安全关机=0%"不一致，
 *     因此做线性重映射 usable = (SOC - X) / (100 - X)，X 为 3.55V 处 SOC，
 *     并在低电量静置时用滤波电压查表结果慢速自校准；
 *   - 最终再做 EMA + 斜率限制，保证显示值不跳变。
 * ========================================================= */
#define BAT_VALID_MIN_V         2.50f
#define BAT_VALID_MAX_V         4.50f
#define BAT_V_MEDIAN_N          3U
#define BAT_V_EMA_ALPHA         0.125f   /* VCELL 滤波，1Hz 采样时间常数约 8s */
#define BAT_FC_EMA_ALPHA        0.25f    /* 芯片 SOC 轻滤波，去 0.39% 量化抖动 */
#define BAT_SOC_EMA_ALPHA       0.25f    /* 输出电量平滑 */
#define BAT_SOC_SLEW_PER_S      0.5f     /* 输出电量每秒最大变化 %，抑制阶跃 */
#define BAT_FC_VS_V_MAX_DIFF    45.0f    /* 芯片 SOC 与电压查表差异超过该值视为无效样本 */
#define BAT_EMPTY_X_DEFAULT     12.0f    /* 3.55V 处 MAX17048 SOC 的默认估计 */
#define BAT_EMPTY_X_MIN         0.0f
#define BAT_EMPTY_X_MAX         45.0f
#define BAT_LEARN_SOC_V_MAX     30.0f    /* 仅在低电量区自校准，避免高 SOC 区分辨率放大误差 */
#define BAT_LEARN_ALPHA         0.02f    /* 空电点校准速度（约 50s 时间常数） */
#define BAT_V_SLOW_ALPHA        0.0167f  /* 约 60s 慢速电压基线，用于判定静置 */
#define BAT_REST_V_DIFF         0.020f   /* 与慢基线偏差 <20mV 视为电压平稳 */
#define BAT_REST_FC_DIFF        0.30f    /* 与慢基线 SOC 偏差 <0.3% 视为不充不放 */
#define BAT_FC_FAIL_FALLBACK    10U      /* 芯片 SOC 连续无效超过该秒数才退回电压查表 */

typedef struct
{
    bool     has_v;          /* 已收到有效 VCELL 样本 */
    bool     has_fc;         /* 已收到有效芯片 SOC 样本 */
    bool     out_ready;      /* 已初始化输出 */
    uint8_t  fc_fail;        /* 芯片 SOC 连续无效次数 */
    uint8_t  v_n;
    uint8_t  v_pos;
    float    v_hist[BAT_V_MEDIAN_N];
    float    v_filt;         /* 中值 + EMA 后的滤波电压 */
    float    v_slow;         /* 慢速电压基线 */
    float    fc_smooth;      /* 滤波后的芯片 SOC */
    float    fc_slow;        /* 慢速 SOC 基线 */
    float    soc_v;          /* 滤波电压查表得到的可用电量 */
    float    soc_out;        /* 最终输出电量 */
    float    x_empty;        /* 3.55V 处芯片 SOC（空电点） */
} battery_filter_t;

static battery_filter_t s_batf;

static void battery_filter_reset(void)
{
    memset(&s_batf, 0, sizeof(s_batf));
    s_batf.x_empty = BAT_EMPTY_X_DEFAULT;
}

/* 中值滤波：抑制单次 I2C 读数毛刺 */
static float battery_v_median(const battery_filter_t *f)
{
    float a = f->v_hist[0];
    float b = f->v_hist[1];
    float c = f->v_hist[2];
    float t;

    if (a > b) { t = a; a = b; b = t; }
    if (b > c) { t = b; b = c; c = t; }
    if (a > b) { t = a; a = b; b = t; }
    return b;
}

/* 芯片 SOC 线性重映射：0% 对应安全关机电压，100% 对应满电 */
static float battery_usable_from_fc(float fc, float x_empty)
{
    if (fc <= x_empty)
    {
        return 0.0f;
    }
    return (fc - x_empty) * 100.0f / (100.0f - x_empty);
}

/* =========================================================
 * BATTERY INIT
 * ========================================================= */
static void Init_Battery(battery_module_t *m)
{
    m->ctx.handle = &dev_max17048;
    m->ctx.write_reg = generic_i2c_write;
    m->ctx.read_reg  = generic_i2c_read;

    battery_filter_reset();
    max17048_init(&m->ctx);
}



/* =========================================================
 * ENV INIT (SHT40)
 * ========================================================= */
static void Init_Env(env_module_t *m)
{
    m->ctx.handle = &dev_sht40;
    m->ctx.write_reg = NULL;
    m->ctx.read_reg  = NULL;
}


static void lis3dh_manual_init(lis3dh_ctx_t *ctx)
{
    uint8_t data;

    // 软件复位。
    data = 0x80;
    ctx->write_reg(ctx->handle, LIS3DH_CTRL_REG5, &data, 1);
    vTaskDelay(pdMS_TO_TICKS(10));

    // 100Hz 正常模式，开启 XYZ。
    data = 0x67;
    ctx->write_reg(ctx->handle, LIS3DH_CTRL_REG1, &data, 1);

    // BDU=1，量程 ±2g。
    data = 0x80;
    ctx->write_reg(ctx->handle, LIS3DH_CTRL_REG4, &data, 1);

    // 开高通滤波。
    data = 0x01;
    ctx->write_reg(ctx->handle, LIS3DH_CTRL_REG2, &data, 1);

    // 运动中断配置。
    data = 0x7F;
    ctx->write_reg(ctx->handle, LIS3DH_INT1_CFG, &data, 1);

    data = 8;
    ctx->write_reg(ctx->handle, LIS3DH_INT1_THS, &data, 1);

    data = 1;
    ctx->write_reg(ctx->handle, LIS3DH_INT1_DUR, &data, 1);

    data = 0x40;
    ctx->write_reg(ctx->handle, LIS3DH_CTRL_REG3, &data, 1);
}

static void Init_Motion(motion_module_t *m)
{
    m->ctx.handle = &dev_lis3dh;
    m->ctx.write_reg = generic_i2c_write;
    m->ctx.read_reg = generic_i2c_read;
    lis3dh_manual_init(&m->ctx);
}

/**
 * @brief  读取一次运动数据并写入后端缓冲
 */
void Update_Motion(motion_module_t *m)
{
    int16_t raw[3];

    if (lis3dh_acceleration_raw_get(&m->ctx, raw) == 0)
    {
        uint8_t back_buf = 1 - m->buf_idx;
        m->x[back_buf] = raw[0];
        m->y[back_buf] = raw[1];
        m->z[back_buf] = raw[2];
    }
}
/* =========================================================
 * ENV UPDATE (SHT40)
 * ========================================================= */
void Update_Env(env_module_t *m)
{
    uint8_t cmd = SHT40_MEAS_HIGH_PRECISION;
    uint8_t rx[6];

    generic_i2c_t *dev = (generic_i2c_t *)m->ctx.handle;

    if (sht40_write_cmd(dev, cmd) != 0)
        return;

    vTaskDelay(pdMS_TO_TICKS(10));

    if (sht40_read_data(dev, rx, 6) != 0)
        return;

    if (SHT40_CRC8(&rx[0], 2) != rx[2]) return;
    if (SHT40_CRC8(&rx[3], 2) != rx[5]) return;

    uint16_t t = (rx[0] << 8) | rx[1];
    uint16_t h = (rx[3] << 8) | rx[4];

    taskENTER_CRITICAL();
    m->temp = sht40_convert_temp(t);
    m->hum  = sht40_convert_hum(h);
    taskEXIT_CRITICAL();
}

/* =========================================================
 * BATTERY UPDATE
 * ========================================================= */
/* 单节锂电安全电压区间映射：3.55V(安全关机/0%) ~ 4.20V(满电/100%) 分段线性。
 * 作为电压基准，用于低电量区校准芯片 SOC 的空电点和读取异常时的兜底。 */
static float battery_soc_from_voltage(float v)
{
    static const struct
    {
        float v;
        float pct;
    } tbl[] = {
        { BATTERY_FULL_VOLTAGE,     100.0f },
        { 4.10f,                     88.0f },
        { 4.00f,                     75.0f },
        { 3.90f,                     62.0f },
        { 3.80f,                     48.0f },
        { 3.70f,                     32.0f },
        { 3.65f,                     22.0f },
        { 3.60f,                     12.0f },
        { BATTERY_SAFE_OFF_VOLTAGE,   0.0f },
    };
    uint32_t i;
    uint32_t n = (uint32_t)(sizeof(tbl) / sizeof(tbl[0]));

    if (v >= tbl[0].v)
    {
        return 100.0f;
    }
    if (v <= tbl[n - 1U].v)
    {
        return 0.0f;
    }
    for (i = 1U; i < n; i++)
    {
        if (v >= tbl[i].v)
        {
            float v0 = tbl[i - 1U].v;
            float v1 = tbl[i].v;
            float p0 = tbl[i - 1U].pct;
            float p1 = tbl[i].pct;

            return p1 + (v - v1) * (p0 - p1) / (v0 - v1);
        }
    }
    return 0.0f;
}

void Update_Battery(battery_module_t *m)
{
    float fc_raw = 0.0f;
    float mv = 0.0f;
    bool got_fc = (max17048_get_soc(&m->ctx, &fc_raw) == 0);
    bool got_mv = (max17048_get_vcell(&m->ctx, &mv) == 0);
    float vbat = mv / 1000.0f;
    bool v_ok = got_mv && (vbat >= BAT_VALID_MIN_V) && (vbat <= BAT_VALID_MAX_V);
    bool fc_ok = got_fc && (fc_raw >= 0.0f) && (fc_raw <= 100.0f);
    float target = -1.0f;
    float out;

    /* 1. VCELL：3 点中值滤波 + EMA，排除单次毛刺与瞬时压降 */
    if (v_ok)
    {
        float med;

        s_batf.v_hist[s_batf.v_pos] = vbat;
        s_batf.v_pos = (uint8_t)((s_batf.v_pos + 1U) % BAT_V_MEDIAN_N);
        if (s_batf.v_n < BAT_V_MEDIAN_N)
        {
            s_batf.v_n++;
            /* 样本不足时用最新值填充其余槽，避免 0 参与中值 */
            {
                uint8_t i;
                for (i = s_batf.v_n; i < BAT_V_MEDIAN_N; i++)
                {
                    s_batf.v_hist[i] = vbat;
                }
            }
        }
        med = battery_v_median(&s_batf);
        if (!s_batf.has_v)
        {
            s_batf.has_v = true;
            s_batf.v_filt = med;
            s_batf.v_slow = med;
        }
        else
        {
            s_batf.v_filt += (med - s_batf.v_filt) * BAT_V_EMA_ALPHA;
            s_batf.v_slow += (s_batf.v_filt - s_batf.v_slow) * BAT_V_SLOW_ALPHA;
        }
        s_batf.soc_v = battery_soc_from_voltage(s_batf.v_filt);
    }

    /* 2. 芯片 SOC：有效性校验（与电压基准相差过大视为重启/异常样本） */
    if (fc_ok)
    {
        if (s_batf.has_v)
        {
            float d = fc_raw - s_batf.soc_v;
            if ((d > BAT_FC_VS_V_MAX_DIFF) || (d < -BAT_FC_VS_V_MAX_DIFF))
            {
                fc_ok = false;
            }
        }
    }
    if (fc_ok)
    {
        s_batf.fc_fail = 0U;
        if (!s_batf.has_fc)
        {
            s_batf.has_fc = true;
            s_batf.fc_smooth = fc_raw;
            s_batf.fc_slow = fc_raw;
        }
        else
        {
            s_batf.fc_smooth += (fc_raw - s_batf.fc_smooth) * BAT_FC_EMA_ALPHA;
            s_batf.fc_slow += (s_batf.fc_smooth - s_batf.fc_slow) * BAT_V_SLOW_ALPHA;
        }
    }
    else if (s_batf.fc_fail < 255U)
    {
        s_batf.fc_fail++;
    }

    /* 3. 目标电量：优先用芯片 SOC 重映射；长期无效时才退回滤波电压查表，偶发失败保持原值 */
    if (fc_ok && s_batf.has_fc)
    {
        target = battery_usable_from_fc(s_batf.fc_smooth, s_batf.x_empty);
    }
    else if ((!s_batf.has_fc || (s_batf.fc_fail >= BAT_FC_FAIL_FALLBACK)) && s_batf.has_v)
    {
        target = s_batf.soc_v;
    }
    if (target < 0.0f)
    {
        return;     /* 尚无任何有效样本，保持上次输出 */
    }
    if (target > 100.0f)
    {
        target = 100.0f;
    }

    /* 4. 输出平滑：EMA + 每秒斜率限制，避免显示跳变 */
    if (!s_batf.out_ready)
    {
        s_batf.out_ready = true;
        s_batf.soc_out = target;
    }
    else
    {
        float prev = s_batf.soc_out;
        float d;

        s_batf.soc_out = prev + (target - prev) * BAT_SOC_EMA_ALPHA;
        d = s_batf.soc_out - prev;
        if (d > BAT_SOC_SLEW_PER_S)
        {
            s_batf.soc_out = prev + BAT_SOC_SLEW_PER_S;
        }
        else if (d < -BAT_SOC_SLEW_PER_S)
        {
            s_batf.soc_out = prev - BAT_SOC_SLEW_PER_S;
        }
        if (s_batf.soc_out < 0.0f)
        {
            s_batf.soc_out = 0.0f;
        }
        else if (s_batf.soc_out > 100.0f)
        {
            s_batf.soc_out = 100.0f;
        }
    }
    out = s_batf.soc_out;

    /* 5. 低电量静置区自校准空电点 X：usable=(SOC-X)/(100-X) 与电压查表一致 */
    if (v_ok && fc_ok && s_batf.has_v && s_batf.has_fc &&
        (s_batf.soc_v >= 2.0f) && (s_batf.soc_v <= BAT_LEARN_SOC_V_MAX))
    {
        float dv = s_batf.v_filt - s_batf.v_slow;
        float dfc = s_batf.fc_smooth - s_batf.fc_slow;

        /* 电压平稳（非充电上升、非负载跌落）且 SOC 不在快速变化才学习 */
        if ((dv <= 0.005f) && (dv >= -BAT_REST_V_DIFF) &&
            (dfc <= BAT_REST_FC_DIFF) && (dfc >= -BAT_REST_FC_DIFF))
        {
            float x = 100.0f * (s_batf.fc_smooth - s_batf.soc_v) / (100.0f - s_batf.soc_v);

            if (x < BAT_EMPTY_X_MIN)
            {
                x = BAT_EMPTY_X_MIN;
            }
            else if (x > BAT_EMPTY_X_MAX)
            {
                x = BAT_EMPTY_X_MAX;
            }
            s_batf.x_empty += (x - s_batf.x_empty) * BAT_LEARN_ALPHA;
            if (s_batf.x_empty < BAT_EMPTY_X_MIN)
            {
                s_batf.x_empty = BAT_EMPTY_X_MIN;
            }
            else if (s_batf.x_empty > BAT_EMPTY_X_MAX)
            {
                s_batf.x_empty = BAT_EMPTY_X_MAX;
            }
        }
    }

    taskENTER_CRITICAL();
    m->soc = out;
    if (v_ok)
    {
        m->voltage = vbat;
    }
    taskEXIT_CRITICAL();
}

void Sensors_GetSnapshot(sensor_snapshot_t *out)
{
    if (out == NULL)
    {
        return;
    }
    taskENTER_CRITICAL();
    out->soc     = g_sensors_battery.soc;
    out->voltage = g_sensors_battery.voltage;
    out->temp    = g_sensors_environment.temp;
    out->hum     = g_sensors_environment.hum;
    taskEXIT_CRITICAL();
}

/**
 * @brief  切换运动数据双缓冲
 */
void Motion_SwapBuffer(motion_module_t *m)
{
    m->buf_idx = 1 - m->buf_idx;
}

/**
 * @brief  传感器应用层初始化入口
 */
int32_t APP_Sensors_Init(void)
{
    Init_Motion(&g_sensors_motion);
    Init_Battery(&g_sensors_battery);
    Init_Env(&g_sensors_environment);
    return 0;
}

/**
 * @brief  传感器应用层周期更新入口
 */
int32_t APP_Sensors_Update(void)
{
    Update_Motion(&g_sensors_motion);
        Update_Env(&g_sensors_environment);
            Update_Battery(&g_sensors_battery);
    return 0;
}
