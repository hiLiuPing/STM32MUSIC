#ifndef __FONT_SERVICE_H__
#define __FONT_SERVICE_H__

/*
 * 外置点阵字库服务接口（APP 层契约）：StorageTask 独占 FatFs，按字形请求读取
 * SD 卡 font 目录下的 1bpp 字库文件；UI 侧只负责缓存与绘制。
 *
 * 字库文件格式（heiti_1_12.bin / heiti_1_16.bin，由 font_bin_maker 生成）：
 *   - 无文件头，扁平字形数组，每个字形 size*size 位、1bpp、行主序、高位在左；
 *   - 字形顺序：0x20-0x7F(96) -> 0x4E00-0x9FA5(20902) -> 0xFF01-0xFF60(96)
 *                -> 0x00B0-0x00BE(15) -> 0x3000-0x303F(64)，共 21173 个。
 */

#include <stdint.h>

#define FONT_SIZE_COUNT         2U
#define FONT_GLYPH_MAX_BYTES    32U

typedef enum
{
    FONT_SIZE_12 = 0,   /* 12x12，小号字（歌词/状态/标签） */
    FONT_SIZE_16 = 1,   /* 16x16，UI 正文字（菜单/弹窗/标题） */
} font_size_id_t;

/* UI -> StorageTask：请求一个 Unicode 码点的字形位图 */
typedef struct
{
    uint8_t  size_id;       /* font_size_id_t */
    uint8_t  reserved[3];
    uint32_t cp;            /* Unicode code point */
} font_req_t;

/* StorageTask -> UI：字形响应（bitmap 按字库原始位流存放） */
typedef struct
{
    uint8_t  size_id;
    int8_t   status;        /* 0 成功；-1 字库文件不存在；-2 码点不在字库内；-9 存储挂起；其它读错误 */
    uint8_t  px;            /* 字形边长（12/16） */
    uint8_t  reserved;
    uint32_t cp;
    uint8_t  bitmap[FONT_GLYPH_MAX_BYTES];
} font_resp_t;

#endif /* __FONT_SERVICE_H__ */
