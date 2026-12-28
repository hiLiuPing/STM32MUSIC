/*
 * minimp3 解码库编译入口（STM32F407 适配）。
 *
 * 说明：
 *  - MINIMP3_ONLY_MP3：只保留 MPEG Layer III 解码，去掉 Layer I/II 代码以省 Flash；
 *  - MINIMP3_NO_SIMD：Cortex-M4 无 NEON/SSE，强制标量浮点路径；
 *  - 暂存区 mp3dec_scratch_t 已在 minimp3.h 中改为 .ccmram 静态变量，避免占用任务栈；
 *  - 本文件只提供解码必需符号，不依赖 malloc/math.h，不启用 minimp3_ex 的固定缓冲版本。
 */
#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
