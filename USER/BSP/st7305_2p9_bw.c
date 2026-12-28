#include "st7305_2p9_bw.h"
#include <string.h>

#define ABS_DIFF(x, y)     (((x) > (y)) ? ((x) - (y)) : ((y) - (x)))
#define SWAP_INT16(a, b)   do { int16_t _t = (a); (a) = (b); (b) = _t; } while (0)
#define MAX_POLYGON_VERTS  32

static inline int16_t s16_min(int16_t a, int16_t b) { return (a < b) ? a : b; }
static inline int16_t s16_max(int16_t a, int16_t b) { return (a > b) ? a : b; }


/*
 * 面板显存双缓冲（乒乓）：DMA 从 s_gram[s_front_idx] 读取发送，同时 CPU 把
 * 下一帧构建到 s_gram[s_back_idx]；flush 提交时交换两个索引。
 * 注意：STM32F407 的 DMA 不能访问 CCM，因此缓冲必须放在 SRAM（.sram2_dma
 * 由链接脚本定位到 SRAM2，DMA2 可访问）。
 */
static uint8_t s_gram[2][ST7305_BUFFER_SIZE]
    __attribute__((section(".sram2_dma"), aligned(4)));
static uint8_t s_front_idx = 0U;   /* 当前已提交 / 正在被 DMA 读取的缓冲 */
static uint8_t s_back_idx = 1U;    /* CPU 正在构建下一帧的缓冲 */
#define ST7305_BACK_BUF (s_gram[s_back_idx])

static bool s_hpm_mode = false;
static bool s_lpm_mode = false;
static volatile bool s_transfer_busy = false;

static bool s_pending_region_valid = false;
static int16_t s_pending_x = 0;
static int16_t s_pending_y = 0;
static int16_t s_pending_width = 0;
static int16_t s_pending_height = 0;

/* 0 = 默认横屏 384x168（对应原驱动 (167 - y, x) 映射） */
static uint8_t s_rotation = 0;
static ST7305_QuantizeMode_t s_quantize_mode = ST7305_QUANTIZE_THRESHOLD;

#define ST7305_DMA_TIMEOUT_MS   100U

/* 等待上一帧 DMA 发送完成；超时则中止传输并释放片选，避免总线卡死。 */
static void st7305_dma_wait_idle(void) {
    uint32_t t0;

    if (!s_transfer_busy) {
        return;
    }
    t0 = HAL_GetTick();
    while (s_transfer_busy && ((HAL_GetTick() - t0) < ST7305_DMA_TIMEOUT_MS)) {
        /* 等待 DMA 完成中断置 s_transfer_busy=false */
    }
    if (s_transfer_busy) {
        (void)HAL_SPI_Abort(ST7305_SPI_HANDLE);
        CS_HIGH();
        s_transfer_busy = false;
    }
}

static void st7305_spi_write_bytes(const uint8_t *data, uint32_t len) {
    while (len > 0U) {
        uint16_t chunk = (len > 0xFFFFU) ? 0xFFFFU : (uint16_t)len;
        HAL_SPI_Transmit(ST7305_SPI_HANDLE, (uint8_t *)data, chunk, HAL_MAX_DELAY);
        data += chunk;
        len -= chunk;
    }
}

void ST7305_WriteRegister(uint8_t reg) {
    /* 寄存器操作前必须等上一帧整屏 DMA 结束，否则会与正在发送的像素流冲突 */
    st7305_dma_wait_idle();
    DC_LOW();
    CS_LOW();
    HAL_SPI_Transmit(ST7305_SPI_HANDLE, &reg, 1U, HAL_MAX_DELAY);
    CS_HIGH();
}

void ST7305_WriteParameter(uint8_t data) {
    st7305_dma_wait_idle();
    DC_HIGH();
    CS_LOW();
    HAL_SPI_Transmit(ST7305_SPI_HANDLE, &data, 1U, HAL_MAX_DELAY);
    CS_HIGH();
}

void ST7305_Reset(void) {
    RES_HIGH();
    HAL_Delay(10);
    RES_LOW();
    HAL_Delay(10);
    RES_HIGH();
    HAL_Delay(10);
}

static void st7305_initial_regs(void) {
    ST7305_Reset();

    /* 7305 */
    ST7305_WriteRegister(0xD6); /* NVM Load Control */
    ST7305_WriteParameter(0x13);
    ST7305_WriteParameter(0x02);

    ST7305_WriteRegister(0xD1); /* Booster Enable */
    ST7305_WriteParameter(0x01);

    ST7305_WriteRegister(0xC0); /* Gate Voltage Setting */
    ST7305_WriteParameter(0x12);
    ST7305_WriteParameter(0x0A);

    /* VLC=3.6V (12/-5)(delta Vp=0.6V) */
    ST7305_WriteRegister(0xC1); /* VSHP Setting (4.8V) */
    ST7305_WriteParameter(115);
    ST7305_WriteParameter(0x3E);
    ST7305_WriteParameter(0x3C);
    ST7305_WriteParameter(0x3C);

    ST7305_WriteRegister(0xC2); /* VSLP Setting (0.98V) */
    ST7305_WriteParameter(0);
    ST7305_WriteParameter(0x21);
    ST7305_WriteParameter(0x23);
    ST7305_WriteParameter(0x23);

    ST7305_WriteRegister(0xC4); /* VSHN Setting (-3.6V) */
    ST7305_WriteParameter(50);
    ST7305_WriteParameter(0x5C);
    ST7305_WriteParameter(0x5A);
    ST7305_WriteParameter(0x5A);

    ST7305_WriteRegister(0xC5); /* VSLN Setting (0.22V) */
    ST7305_WriteParameter(50);
    ST7305_WriteParameter(0x35);
    ST7305_WriteParameter(0x37);
    ST7305_WriteParameter(0x37);

    ST7305_WriteRegister(0xD8); /* OSC Setting */
    ST7305_WriteParameter(0x80);
    ST7305_WriteParameter(0xE9);

    ST7305_WriteRegister(0xB2); /* Frame Rate Control */
    ST7305_WriteParameter(0x12);

    ST7305_WriteRegister(0xB3); /* Update Period Gate EQ Control in HPM */
    ST7305_WriteParameter(0xE5);
    ST7305_WriteParameter(0xF6);
    ST7305_WriteParameter(0x17);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x71);

    ST7305_WriteRegister(0xB4); /* Update Period Gate EQ Control in LPM */
    ST7305_WriteParameter(0x05);
    ST7305_WriteParameter(0x46);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x77);
    ST7305_WriteParameter(0x76);
    ST7305_WriteParameter(0x45);

    ST7305_WriteRegister(0x62); /* Gate Timing Control */
    ST7305_WriteParameter(0x32);
    ST7305_WriteParameter(0x03);
    ST7305_WriteParameter(0x1F);

    ST7305_WriteRegister(0xB7); /* Source EQ Enable */
    ST7305_WriteParameter(0x13);

    ST7305_WriteRegister(0xB0); /* Gate Line Setting */
    ST7305_WriteParameter(0x60);

    ST7305_WriteRegister(0x11); /* Sleep out */
    HAL_Delay(120);

    ST7305_WriteRegister(0xC9); /* Source Voltage Select */
    ST7305_WriteParameter(0x00);

    ST7305_WriteRegister(0x36); /* Memory Data Access Control */
    ST7305_WriteParameter(0x48);

    ST7305_WriteRegister(0x3A); /* Data Format Select */
    ST7305_WriteParameter(0x11);

    ST7305_WriteRegister(0xB9); /* Gamma Mode Setting */
    ST7305_WriteParameter(0x20);

    ST7305_WriteRegister(0xB8); /* Panel Setting */
    ST7305_WriteParameter(0x29);

    ST7305_WriteRegister(0x2A); /* Column Address Setting */
    ST7305_WriteParameter(0x17);
    ST7305_WriteParameter(0x24);

    ST7305_WriteRegister(0x2B); /* Row Address Setting */
    ST7305_WriteParameter(0x00);
    ST7305_WriteParameter(0xBF);

    ST7305_WriteRegister(0x35); /* TE */
    ST7305_WriteParameter(0x00);

    ST7305_WriteRegister(0xD0); /* Auto power down */
    ST7305_WriteParameter(0xFF);

    ST7305_WriteRegister(0x38); /* HPM ON */
    s_hpm_mode = true;
    s_lpm_mode = false;

    ST7305_WriteRegister(0x29); /* DISPLAY ON */
    ST7305_WriteRegister(0x20); /* Display Inversion Off */

    ST7305_WriteRegister(0xBB); /* Enable Clear RAM */
    ST7305_WriteParameter(0x4F);
}

void ST7305_Init(void) {
    CS_HIGH();
    RES_HIGH();
    st7305_initial_regs();
    ST7305_Fill(0x00);
}

void ST7305_SetAddress(void) {
    ST7305_WriteRegister(0x2A);
    ST7305_WriteParameter(0x17);
    ST7305_WriteParameter(0x24);

    ST7305_WriteRegister(0x2B);
    ST7305_WriteParameter(0x00);
    ST7305_WriteParameter(0xBF);

    ST7305_WriteRegister(0x2C);
}

void ST7305_LowPowerMode(void) {
    if (s_lpm_mode) {
        return;
    }
    s_hpm_mode = false;
    s_lpm_mode = true;

    ST7305_WriteRegister(0xC1);
    ST7305_WriteParameter(115);
    ST7305_WriteParameter(0x3E);
    ST7305_WriteParameter(0x3C);
    ST7305_WriteParameter(0x3C);

    ST7305_WriteRegister(0xC2);
    ST7305_WriteParameter(0);
    ST7305_WriteParameter(0x21);
    ST7305_WriteParameter(0x23);
    ST7305_WriteParameter(0x23);

    ST7305_WriteRegister(0xC4);
    ST7305_WriteParameter(50);
    ST7305_WriteParameter(0x5C);
    ST7305_WriteParameter(0x5A);
    ST7305_WriteParameter(0x5A);

    ST7305_WriteRegister(0xC5);
    ST7305_WriteParameter(50);
    ST7305_WriteParameter(0x35);
    ST7305_WriteParameter(0x37);
    ST7305_WriteParameter(0x37);

    ST7305_WriteRegister(0xC9);
    ST7305_WriteParameter(0x00);

    HAL_Delay(20);
    ST7305_WriteRegister(0x39);
    HAL_Delay(100);
}

void ST7305_HighPowerMode(void) {
    if (s_hpm_mode) {
        return;
    }
    s_hpm_mode = true;
    s_lpm_mode = false;

    ST7305_WriteRegister(0x38);
    HAL_Delay(300);

    ST7305_WriteRegister(0xC1);
    ST7305_WriteParameter(115);
    ST7305_WriteParameter(0x3E);
    ST7305_WriteParameter(0x3C);
    ST7305_WriteParameter(0x3C);

    ST7305_WriteRegister(0xC2);
    ST7305_WriteParameter(0);
    ST7305_WriteParameter(0x21);
    ST7305_WriteParameter(0x23);
    ST7305_WriteParameter(0x23);

    ST7305_WriteRegister(0xC4);
    ST7305_WriteParameter(50);
    ST7305_WriteParameter(0x5C);
    ST7305_WriteParameter(0x5A);
    ST7305_WriteParameter(0x5A);

    ST7305_WriteRegister(0xC5);
    ST7305_WriteParameter(50);
    ST7305_WriteParameter(0x35);
    ST7305_WriteParameter(0x37);
    ST7305_WriteParameter(0x37);

    ST7305_WriteRegister(0xC9);
    ST7305_WriteParameter(0x00);

    HAL_Delay(20);
}

void ST7305_DisplayOn(bool enabled) {
    ST7305_WriteRegister(enabled ? 0x29 : 0x28);
}

void ST7305_DisplaySleep(bool enabled) {
    if (enabled) {
        if (s_lpm_mode) {
            ST7305_WriteRegister(0x38);
            HAL_Delay(300);
        }
        ST7305_WriteRegister(0x10);
        HAL_Delay(100);
    } else {
        ST7305_WriteRegister(0x11);
        HAL_Delay(100);
    }
}

void ST7305_DisplayInversion(bool enabled) {
    ST7305_WriteRegister(enabled ? 0x21 : 0x20);
}

uint8_t *ST7305_GetFrameBuffer(void) {
    return ST7305_BACK_BUF;
}

void ST7305_Fill(uint8_t data) {
    memset(ST7305_BACK_BUF, data, ST7305_BUFFER_SIZE);
}

void ST7305_ClearDisplay(void) {
    memset(ST7305_BACK_BUF, 0x00, ST7305_BUFFER_SIZE);
}

void ST7305_WritePackedPoint(uint16_t physical_x, uint16_t physical_y, bool enabled) {
    if ((physical_x >= ST7305_PANEL_WIDTH) || (physical_y >= ST7305_PANEL_HEIGHT)) {
        return;
    }
    const uint16_t byte_index = (uint16_t)((physical_y / 2U) * ST7305_DATA_WIDTH + (physical_x / 4U));
    const uint8_t bit = (uint8_t)(7U - (uint8_t)((physical_x % 4U) * 2U + (physical_y % 2U)));
    if (enabled) {
        ST7305_BACK_BUF[byte_index] |= (uint8_t)(1U << bit);
    } else {
        ST7305_BACK_BUF[byte_index] &= (uint8_t)(~(1U << bit));
    }
}

/* 横屏 (lx, ly) -> 面板物理 (px, py) */
static inline void landscape_to_physical(int16_t lx, int16_t ly, uint16_t *px, uint16_t *py) {
    *px = (uint16_t)(167 - ly);
    *py = (uint16_t)lx;
}

void ST7305_SetQuantizeMode(ST7305_QuantizeMode_t mode) {
    s_quantize_mode = mode;
}

ST7305_QuantizeMode_t ST7305_GetQuantizeMode(void) {
    return s_quantize_mode;
}

void ST7305_MarkPendingRegion(int16_t x, int16_t y, int16_t width, int16_t height) {
    if ((width <= 0) || (height <= 0)) {
        return;
    }
    const int16_t x0 = s16_max(0, x);
    const int16_t y0 = s16_max(0, y);
    const int16_t x1 = s16_min((int16_t)ST7305_LANDSCAPE_WIDTH, (int16_t)(x + width));
    const int16_t y1 = s16_min((int16_t)ST7305_LANDSCAPE_HEIGHT, (int16_t)(y + height));
    if ((x0 >= x1) || (y0 >= y1)) {
        return;
    }
    if (!s_pending_region_valid) {
        s_pending_x = x0;
        s_pending_y = y0;
        s_pending_width = (int16_t)(x1 - x0);
        s_pending_height = (int16_t)(y1 - y0);
        s_pending_region_valid = true;
        return;
    }
    const int16_t nx0 = s16_min(s_pending_x, x0);
    const int16_t ny0 = s16_min(s_pending_y, y0);
    const int16_t nx1 = s16_max((int16_t)(s_pending_x + s_pending_width), x1);
    const int16_t ny1 = s16_max((int16_t)(s_pending_y + s_pending_height), y1);
    s_pending_x = nx0;
    s_pending_y = ny0;
    s_pending_width = (int16_t)(nx1 - nx0);
    s_pending_height = (int16_t)(ny1 - ny0);
}

void ST7305_BlitRgb565(int16_t x, int16_t y, int16_t width, int16_t height,
                       const uint16_t *pixels) {
    static const uint8_t bayer4x4[16] = {
        0,  8,  2, 10,
        12, 4, 14,  6,
        3, 11,  1,  9,
        15, 7, 13,  5,
    };

    if ((pixels == NULL) || (width <= 0) || (height <= 0)) {
        return;
    }

    for (int16_t row = 0; row < height; ++row) {
        const int16_t ly = (int16_t)(y + row);
        if ((ly < 0) || (ly >= (int16_t)ST7305_LANDSCAPE_HEIGHT)) {
            continue;
        }
        for (int16_t col = 0; col < width; ++col) {
            const int16_t lx = (int16_t)(x + col);
            if ((lx < 0) || (lx >= (int16_t)ST7305_LANDSCAPE_WIDTH)) {
                continue;
            }

            const uint16_t color = pixels[(int32_t)row * width + col];
            const uint8_t red   = (uint8_t)(((color >> 11) & 0x1FU) * 255U / 31U);
            const uint8_t green = (uint8_t)(((color >> 5) & 0x3FU) * 255U / 63U);
            const uint8_t blue  = (uint8_t)((color & 0x1FU) * 255U / 31U);
            const uint8_t luminance = (uint8_t)(
                ((uint16_t)red * 54U + (uint16_t)green * 183U + (uint16_t)blue * 19U) >> 8U);

            uint8_t threshold = ST7305_MONO_THRESHOLD;
            if (s_quantize_mode == ST7305_QUANTIZE_BAYER4X4) {
                threshold = (uint8_t)(bayer4x4[((ly & 3) << 2) | (lx & 3)] * 16U + 8U);
            }

            uint16_t px, py;
            landscape_to_physical(lx, ly, &px, &py);
            ST7305_WritePackedPoint(px, py, luminance < threshold);
        }
    }
    ST7305_MarkPendingRegion(x, y, width, height);
}

void ST7305_BlitMono1(int16_t x, int16_t y, int16_t width, int16_t height,
                      const uint8_t *pixels, uint16_t stride_bytes) {
    if ((pixels == NULL) || (width <= 0) || (height <= 0)) {
        return;
    }

    for (int16_t row = 0; row < height; ++row) {
        const int16_t ly = (int16_t)(y + row);
        if ((ly < 0) || (ly >= (int16_t)ST7305_LANDSCAPE_HEIGHT)) {
            continue;
        }
        const uint8_t *src_row = pixels + (uint32_t)row * stride_bytes;
        for (int16_t col = 0; col < width; ++col) {
            const int16_t lx = (int16_t)(x + col);
            if ((lx < 0) || (lx >= (int16_t)ST7305_LANDSCAPE_WIDTH)) {
                continue;
            }
            bool bit_set = (src_row[col >> 3] & (uint8_t)(0x80U >> (col & 7))) != 0U;
            uint16_t px, py;
            landscape_to_physical(lx, ly, &px, &py);
            ST7305_WritePackedPoint(px, py, bit_set);
        }
    }
    ST7305_MarkPendingRegion(x, y, width, height);
}

void ST7305_DisplayPartial(int16_t x, int16_t y, int16_t width, int16_t height) {
    if ((width <= 0) || (height <= 0)) {
        return;
    }
    st7305_dma_wait_idle();
    const int16_t lx0 = s16_max(0, x);
    const int16_t ly0 = s16_max(0, y);
    const int16_t lx1 = s16_min((int16_t)ST7305_LANDSCAPE_WIDTH, (int16_t)(x + width));
    const int16_t ly1 = s16_min((int16_t)ST7305_LANDSCAPE_HEIGHT, (int16_t)(y + height));
    if ((lx0 >= lx1) || (ly0 >= ly1)) {
        return;
    }

    const uint16_t px0 = (uint16_t)(167 - (ly1 - 1));
    const uint16_t px1 = (uint16_t)(167 - ly0);
    const uint16_t py0 = (uint16_t)lx0;
    const uint16_t py1 = (uint16_t)(lx1 - 1);

    const uint16_t group_x0 = (uint16_t)(px0 / 12U);
    const uint16_t group_x1 = (uint16_t)((px1 > 0U ? (px1 - 1U) : 0U) / 12U);
    const uint16_t row_y0   = (uint16_t)(py0 >> 1);
    const uint16_t row_y1   = (uint16_t)(py1 >> 1);
    const uint8_t  col_start = (uint8_t)(0x17U + group_x0);
    const uint8_t  col_end   = (uint8_t)(0x17U + group_x1);

    ST7305_WriteRegister(0x2A);
    ST7305_WriteParameter(col_start);
    ST7305_WriteParameter(col_end);
    ST7305_WriteRegister(0x2B);
    ST7305_WriteParameter((uint8_t)row_y0);
    ST7305_WriteParameter((uint8_t)row_y1);
    ST7305_WriteRegister(0x2C);

    DC_HIGH();
    CS_LOW();
    s_transfer_busy = true;
    const uint16_t byte_x0 = (uint16_t)(group_x0 * 3U);
    const uint16_t bytes_per_row = (uint16_t)((group_x1 - group_x0 + 1U) * 3U);
    for (uint16_t row = row_y0; row <= row_y1; ++row) {
        st7305_spi_write_bytes(ST7305_BACK_BUF + (uint32_t)row * ST7305_DATA_WIDTH + byte_x0,
                               bytes_per_row);
    }
    CS_HIGH();
    s_transfer_busy = false;
}

void ST7305_Display(void) {
    uint8_t prev_front;
    HAL_StatusTypeDef st;

    /* 确保上一帧 DMA 已经结束，再操作面板寄存器/启动新传输 */
    st7305_dma_wait_idle();

    if (s_pending_region_valid) {
        const int32_t area = (int32_t)s_pending_width * s_pending_height;
        const int32_t screen_area = (int32_t)ST7305_LANDSCAPE_WIDTH * ST7305_LANDSCAPE_HEIGHT;
        if (area * 100 < screen_area * 60) {
            ST7305_DisplayPartial(s_pending_x, s_pending_y, s_pending_width, s_pending_height);
            s_pending_region_valid = false;
            return;
        }
        s_pending_region_valid = false;
    }

    /* 指针交换：后台缓冲成为新的发送缓冲，旧前台缓冲交给 CPU 构建下一帧 */
    prev_front = s_front_idx;
    s_front_idx = s_back_idx;
    s_back_idx = prev_front;

    ST7305_SetAddress();
    DC_HIGH();
    CS_LOW();
    s_transfer_busy = true;
    st = HAL_SPI_Transmit_DMA(ST7305_SPI_HANDLE, s_gram[s_front_idx], ST7305_BUFFER_SIZE);
    if (st != HAL_OK) {
        /* 启动失败回滚指针并释放片选，数据仍保留在后台缓冲等待下次提交 */
        CS_HIGH();
        s_back_idx = s_front_idx;
        s_front_idx = prev_front;
        s_transfer_busy = false;
    }
    /* 成功时由 HAL_SPI_TxCpltCallback（DMA 完成中断）拉高 CS 并清 busy */
}

void ST7305_StartPartialTransfer(int16_t x, int16_t y, int16_t width, int16_t height,
                                 const uint8_t *data, uint16_t stride_bytes) {
    (void)data;
    (void)stride_bytes;
    ST7305_MarkPendingRegion(x, y, width, height);
}

bool ST7305_IsTransferBusy(void) {
    return s_transfer_busy;
}

void ST7305_WaitTransferComplete(void) {
    st7305_dma_wait_idle();
}

void ST7305_SetRotation(uint8_t rot) {
    s_rotation = (uint8_t)(rot & 3U);
}

uint8_t ST7305_GetRotation(void) {
    return s_rotation;
}

int16_t ST7305_GetWidth(void) {
    return (s_rotation & 1U) ? (int16_t)ST7305_LANDSCAPE_HEIGHT : (int16_t)ST7305_LANDSCAPE_WIDTH;
}

int16_t ST7305_GetHeight(void) {
    return (s_rotation & 1U) ? (int16_t)ST7305_LANDSCAPE_WIDTH : (int16_t)ST7305_LANDSCAPE_HEIGHT;
}

/* 将当前旋转下的逻辑坐标映射为 384x168 横屏坐标，再映射为面板物理坐标 */
static void logical_to_landscape(int16_t x, int16_t y, int16_t *lx, int16_t *ly) {
    switch (s_rotation) {
    case 1:
        SWAP_INT16(x, y);
        x = (int16_t)ST7305_LANDSCAPE_WIDTH - x - 1;
        break;
    case 2:
        x = (int16_t)ST7305_LANDSCAPE_WIDTH - x - 1;
        y = (int16_t)ST7305_LANDSCAPE_HEIGHT - y - 1;
        break;
    case 3:
        SWAP_INT16(x, y);
        y = (int16_t)ST7305_LANDSCAPE_HEIGHT - y - 1;
        break;
    default:
        break;
    }
    *lx = x;
    *ly = y;
}

/* 384x168 横屏 1bpp -> 面板显存（4列x2行打包）。rotation 0 专用。 */
void ST7305_BlitMono1Fast(const uint8_t *pixels, uint16_t stride_bytes) {
    if ((pixels == NULL) || (stride_bytes < (ST7305_LANDSCAPE_WIDTH / 8U))) {
        return;
    }
    for (uint16_t r = 0; r < ST7305_DATA_HEIGHT; ++r) {
        const uint8_t sh = (uint8_t)(6U - 2U * (r & 3U));
        /* 输入行主序：pixels[ly * stride + (lx >> 3)]，
         * 同一字节内 lx=2r / 2r+1 对应 bit(sh+1) / bit(sh)，列字节为 r>>2。 */
        const uint8_t *colbase = pixels + (uint32_t)(r >> 2);
        uint8_t *dst = ST7305_BACK_BUF + (uint32_t)r * ST7305_DATA_WIDTH;
        for (uint16_t g = 0; g < ST7305_DATA_WIDTH; ++g) {
            const uint16_t ly = (uint16_t)(ST7305_LANDSCAPE_HEIGHT - 1U - 4U * g);
            const uint8_t p0 = (uint8_t)((colbase[(uint32_t)ly * stride_bytes] >> sh) & 3U);
            const uint8_t p1 = (uint8_t)((colbase[(uint32_t)(ly - 1U) * stride_bytes] >> sh) & 3U);
            const uint8_t p2 = (uint8_t)((colbase[(uint32_t)(ly - 2U) * stride_bytes] >> sh) & 3U);
            const uint8_t p3 = (uint8_t)((colbase[(uint32_t)(ly - 3U) * stride_bytes] >> sh) & 3U);
            dst[g] = (uint8_t)((p0 << 6) | (p1 << 4) | (p2 << 2) | p3);
        }
    }
    s_pending_region_valid = false;
}

void ST7305_DrawPixel(int16_t x, int16_t y, uint16_t color) {
    if ((x >= 0) && (x < ST7305_GetWidth()) && (y >= 0) && (y < ST7305_GetHeight())) {
        int16_t lx, ly;
        uint16_t px, py;
        logical_to_landscape(x, y, &lx, &ly);
        landscape_to_physical(lx, ly, &px, &py);
        ST7305_WritePackedPoint(px, py, (color != 0U));
    }
}

void ST7305_DrawFastHLine(int16_t x, int16_t y, int16_t len, uint16_t color) {
    for (int16_t i = 0; i < len; i++) {
        ST7305_DrawPixel((int16_t)(x + i), y, color);
    }
}

void ST7305_DrawFastVLine(int16_t x, int16_t y, int16_t len, uint16_t color) {
    for (int16_t i = 0; i < len; i++) {
        ST7305_DrawPixel(x, (int16_t)(y + i), color);
    }
}

void ST7305_DrawLine(int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint16_t color) {
    int dx = ABS_DIFF(x2, x1);
    int dy = ABS_DIFF(y2, y1);
    int sx = (x1 < x2) ? 1 : -1;
    int sy = (y1 < y2) ? 1 : -1;
    int err = dx - dy;

    while (1) {
        ST7305_DrawPixel(x1, y1, color);
        if ((x1 == x2) && (y1 == y2)) {
            break;
        }
        int e2 = 2 * err;
        if (e2 > -dy) {
            err -= dy;
            x1 = (int16_t)(x1 + sx);
        }
        if (e2 < dx) {
            err += dx;
            y1 = (int16_t)(y1 + sy);
        }
    }
}

void ST7305_DrawTriangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                         uint16_t x3, uint16_t y3, uint16_t color) {
    ST7305_DrawLine((int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2, color);
    ST7305_DrawLine((int16_t)x2, (int16_t)y2, (int16_t)x3, (int16_t)y3, color);
    ST7305_DrawLine((int16_t)x3, (int16_t)y3, (int16_t)x1, (int16_t)y1, color);
}

void ST7305_DrawFilledTriangle(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1,
                               uint16_t x2, uint16_t y2, uint16_t color) {
    uint16_t pts[6] = {x0, y0, x1, y1, x2, y2};
    ST7305_DrawFilledPolygon(pts, 3, color);
}

void ST7305_DrawRectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color) {
    ST7305_DrawLine((int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y1, color);
    ST7305_DrawLine((int16_t)x2, (int16_t)y1, (int16_t)x2, (int16_t)y2, color);
    ST7305_DrawLine((int16_t)x2, (int16_t)y2, (int16_t)x1, (int16_t)y2, color);
    ST7305_DrawLine((int16_t)x1, (int16_t)y2, (int16_t)x1, (int16_t)y1, color);
}

void ST7305_DrawFilledRectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color) {
    for (uint16_t y = y1; y <= y2; y++) {
        for (uint16_t x = x1; x <= x2; x++) {
            ST7305_DrawPixel((int16_t)x, (int16_t)y, color);
        }
    }
}

void ST7305_DrawCircle(uint16_t xc, uint16_t yc, uint16_t r, uint16_t color) {
    int16_t x = 0;
    int16_t y = (int16_t)r;
    int16_t d = (int16_t)(3 - 2 * r);

    while (x <= y) {
        ST7305_DrawPixel((int16_t)xc + x, (int16_t)yc + y, color);
        ST7305_DrawPixel((int16_t)xc - x, (int16_t)yc + y, color);
        ST7305_DrawPixel((int16_t)xc + x, (int16_t)yc - y, color);
        ST7305_DrawPixel((int16_t)xc - x, (int16_t)yc - y, color);
        ST7305_DrawPixel((int16_t)xc + y, (int16_t)yc + x, color);
        ST7305_DrawPixel((int16_t)xc - y, (int16_t)yc + x, color);
        ST7305_DrawPixel((int16_t)xc + y, (int16_t)yc - x, color);
        ST7305_DrawPixel((int16_t)xc - y, (int16_t)yc - x, color);
        if (d < 0) {
            d = (int16_t)(d + 4 * x + 6);
        } else {
            d = (int16_t)(d + 4 * (x - y) + 10);
            y--;
        }
        x++;
    }
}

void ST7305_DrawFilledCircle(int16_t centerX, int16_t centerY, int16_t radius, uint16_t color) {
    int16_t x = radius;
    int16_t y = 0;
    int16_t decisionOver2 = (int16_t)(1 - x);

    while (x >= y) {
        for (int16_t i = centerX - x; i <= centerX + x; i++) {
            ST7305_DrawPixel(i, centerY + y, color);
            ST7305_DrawPixel(i, centerY - y, color);
        }
        for (int16_t i = centerX - y; i <= centerX + y; i++) {
            ST7305_DrawPixel(i, centerY + x, color);
            ST7305_DrawPixel(i, centerY - x, color);
        }

        y++;
        if (decisionOver2 <= 0) {
            decisionOver2 = (int16_t)(decisionOver2 + 2 * y + 1);
        } else {
            x--;
            decisionOver2 = (int16_t)(decisionOver2 + 2 * (y - x) + 1);
        }
    }
}

void ST7305_DrawPolygon(const uint16_t *points, int n, uint16_t color) {
    if ((points == NULL) || (n < 2)) {
        return;
    }
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        ST7305_DrawLine((int16_t)points[2 * i], (int16_t)points[2 * i + 1],
                        (int16_t)points[2 * j], (int16_t)points[2 * j + 1], color);
    }
}

void ST7305_DrawFilledPolygon(const uint16_t *points, int n, uint16_t color) {
    if ((points == NULL) || (n < 3) || (n > MAX_POLYGON_VERTS)) {
        return;
    }

    int minY = points[1];
    int maxY = points[1];
    for (int i = 1; i < n; ++i) {
        int y = points[2 * i + 1];
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
    }

    int intersections[2 * MAX_POLYGON_VERTS];

    for (int y = minY; y <= maxY; ++y) {
        int intersectionCount = 0;
        for (int i = 0; i < n; ++i) {
            int nextIndex = (i + 1) % n;
            int x1 = points[2 * i];
            int y1 = points[2 * i + 1];
            int x2 = points[2 * nextIndex];
            int y2 = points[2 * nextIndex + 1];
            if ((y1 <= y && y2 > y) || (y2 <= y && y1 > y)) {
                intersections[intersectionCount++] = x1 + (y - y1) * (x2 - x1) / (y2 - y1);
            }
        }

        for (int i = 0; i < intersectionCount - 1; ++i) {
            for (int j = i + 1; j < intersectionCount; ++j) {
                if (intersections[i] > intersections[j]) {
                    int temp = intersections[i];
                    intersections[i] = intersections[j];
                    intersections[j] = temp;
                }
            }
        }

        for (int i = 0; i < intersectionCount; i += 2) {
            for (int x = intersections[i]; x < intersections[i + 1]; ++x) {
                ST7305_DrawPixel((int16_t)x, (int16_t)y, color);
            }
        }
    }
}
/* SPI1 DMA 整屏发送完成/错误回调：拉高片选并释放显存缓冲。
 * HAL_SPI_Transmit_DMA 完成时在 DMA2 Stream5 中断上下文调用。 */
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *hspi) {
    if (hspi == ST7305_SPI_HANDLE) {
        CS_HIGH();
        s_transfer_busy = false;
    }
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *hspi) {
    if (hspi == ST7305_SPI_HANDLE) {
        CS_HIGH();
        s_transfer_busy = false;
    }
}
