#ifndef __ST7305_2P9_BW_H__
#define __ST7305_2P9_BW_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>
#include "main.h"  /* 按工程修改为对应 HAL 头文件 */

/* ==================== 硬件接口配置 ==================== */
extern SPI_HandleTypeDef hspi1;
#define ST7305_SPI_HANDLE          (&hspi1)

#define ST7305_CS_PORT             SPI1_CS_GPIO_Port
#define ST7305_CS_PIN              SPI1_CS_Pin

#define ST7305_DC_PORT             SPI1_DC_GPIO_Port
#define ST7305_DC_PIN              SPI1_DC_Pin

#define ST7305_RES_PORT            SPI1_RST_GPIO_Port
#define ST7305_RES_PIN             SPI1_RST_Pin

 



/* ==================== 横屏 384x168 与面板打包参数 ==================== */
#define ST7305_LANDSCAPE_WIDTH     384U
#define ST7305_LANDSCAPE_HEIGHT    168U

/* 面板物理参数（168x384 -> 42字节/行 * 192行 = 8064字节） */
#define ST7305_PANEL_WIDTH         168U
#define ST7305_PANEL_HEIGHT        384U
#define ST7305_DATA_WIDTH          42U
#define ST7305_DATA_HEIGHT         192U
#define ST7305_BUFFER_SIZE         (ST7305_DATA_WIDTH * ST7305_DATA_HEIGHT)

#define ST7305_MONO_THRESHOLD      128U

#define CS_LOW()   HAL_GPIO_WritePin(ST7305_CS_PORT, ST7305_CS_PIN, GPIO_PIN_RESET)
#define CS_HIGH()  HAL_GPIO_WritePin(ST7305_CS_PORT, ST7305_CS_PIN, GPIO_PIN_SET)
#define DC_LOW()   HAL_GPIO_WritePin(ST7305_DC_PORT, ST7305_DC_PIN, GPIO_PIN_RESET)
#define DC_HIGH()  HAL_GPIO_WritePin(ST7305_DC_PORT, ST7305_DC_PIN, GPIO_PIN_SET)
#define RES_LOW()  HAL_GPIO_WritePin(ST7305_RES_PORT, ST7305_RES_PIN, GPIO_PIN_RESET)
#define RES_HIGH() HAL_GPIO_WritePin(ST7305_RES_PORT, ST7305_RES_PIN, GPIO_PIN_SET)

typedef enum {
    ST7305_QUANTIZE_THRESHOLD = 0,
    ST7305_QUANTIZE_BAYER4X4  = 1
} ST7305_QuantizeMode_t;

/* ==================== 初始化与寄存器 ==================== */
void ST7305_Init(void);
void ST7305_Reset(void);
void ST7305_WriteRegister(uint8_t reg);
void ST7305_WriteParameter(uint8_t data);
void ST7305_SetAddress(void);

/* 电源与显示控制 */
void ST7305_LowPowerMode(void);
void ST7305_HighPowerMode(void);
void ST7305_DisplayOn(bool enabled);
void ST7305_DisplaySleep(bool enabled);
void ST7305_DisplayInversion(bool enabled);

/* 显存与刷新 */
uint8_t *ST7305_GetFrameBuffer(void);
void ST7305_Fill(uint8_t data);
void ST7305_ClearDisplay(void);
void ST7305_Display(void);
void ST7305_DisplayPartial(int16_t x, int16_t y, int16_t width, int16_t height);
void ST7305_MarkPendingRegion(int16_t x, int16_t y, int16_t width, int16_t height);
void ST7305_StartPartialTransfer(int16_t x, int16_t y, int16_t width, int16_t height,
                                 const uint8_t *data, uint16_t stride_bytes);
bool ST7305_IsTransferBusy(void);
void ST7305_WaitTransferComplete(void);

/* 量化与位图拷贝（按 384x168 横屏坐标） */
void ST7305_SetQuantizeMode(ST7305_QuantizeMode_t mode);
ST7305_QuantizeMode_t ST7305_GetQuantizeMode(void);
void ST7305_BlitRgb565(int16_t x, int16_t y, int16_t width, int16_t height,
                       const uint16_t *pixels);
void ST7305_BlitMono1(int16_t x, int16_t y, int16_t width, int16_t height,
                      const uint8_t *pixels, uint16_t stride_bytes);
/* 快速整屏刷新：pixels 为 384x168 横屏 1bpp（bit7=最左），直接写入面板显存，
 * 随后调用 ST7305_Display() 整屏输出（仅 rotation 0）。 */
void ST7305_BlitMono1Fast(const uint8_t *pixels, uint16_t stride_bytes);

/* ==================== 横屏 384x168 UI 绘图原语 ==================== */
void ST7305_SetRotation(uint8_t rot);
uint8_t ST7305_GetRotation(void);
int16_t ST7305_GetWidth(void);
int16_t ST7305_GetHeight(void);

void ST7305_WritePackedPoint(uint16_t physical_x, uint16_t physical_y, bool enabled);
void ST7305_DrawPixel(int16_t x, int16_t y, uint16_t color);
void ST7305_DrawFastHLine(int16_t x, int16_t y, int16_t len, uint16_t color);
void ST7305_DrawFastVLine(int16_t x, int16_t y, int16_t len, uint16_t color);
void ST7305_DrawLine(int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint16_t color);
void ST7305_DrawTriangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2,
                         uint16_t x3, uint16_t y3, uint16_t color);
void ST7305_DrawFilledTriangle(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1,
                               uint16_t x2, uint16_t y2, uint16_t color);
void ST7305_DrawRectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
void ST7305_DrawFilledRectangle(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2, uint16_t color);
void ST7305_DrawCircle(uint16_t xc, uint16_t yc, uint16_t r, uint16_t color);
void ST7305_DrawFilledCircle(int16_t centerX, int16_t centerY, int16_t radius, uint16_t color);
void ST7305_DrawPolygon(const uint16_t *points, int n, uint16_t color);
void ST7305_DrawFilledPolygon(const uint16_t *points, int n, uint16_t color);

#ifdef __cplusplus
}
#endif

#endif /* __ST7305_2P9_BW_H__ */