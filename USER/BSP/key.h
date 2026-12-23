#ifndef __KEY_H__
#define __KEY_H__

#ifdef __cplusplus
extern "C" {
#endif

#pragma once

#include "main.h"
#include <stdint.h>
#include <stdbool.h>

// 时间参数（单位：ms）


#define OS_SUPPORT 1

#define KEY_LONG_THRESHOLD_MS    500 // 长按判定时间
#define KEY_REPEAT_INTERVAL_MS   150 // 连发间隔时间
#define KEY_DEBOUNCE_MS          3   // 消抖时间

/* 掩码工具（位索引即 key_id_t） */
#define KEY_BIT(id)             (1U << (uint8_t)(id))
#define KEY_ALL_MASK            ((uint32_t)((KEY_ID_MAX >= 32) ? 0xFFFFFFFFu : ((1u << KEY_ID_MAX) - 1)))


//KEYP (电源键 SW -> PA0)
#define KEYB_PORT	SW_GPIO_Port
#define KEYB_PIN	SW_Pin

//KEY_LEFT / KEY_OK / KEY_RIGHT (PC0/PC1/PC2)
#define KEY_LEFT_PORT	KEY_LEFT_GPIO_Port
#define KEY_LEFT_PIN	KEY_LEFT_Pin
#define KEY_OK_PORT	KEY_OK_GPIO_Port
#define KEY_OK_PIN	KEY_OK_Pin
#define KEY_RIGHT_PORT	KEY_RIGHT_GPIO_Port
#define KEY_RIGHT_PIN	KEY_RIGHT_Pin
// #define SW_Pin GPIO_PIN_2
// #define SW_GPIO_Port GPIOA


// //KEYU
// #define KEYN_PORT	SW_UP_GPIO_Port
// #define KEYN_PIN	SW_UP_Pin

// //KEYM
// #define KEYL_PORT	SW_MIDLE_GPIO_Port
// #define KEYL_PIN	SW_MIDLE_Pin

// //KEYD
// #define KEYR_PORT	SW_DOWN_GPIO_Port
// #define KEYR_PIN	SW_DOWN_Pin




// //KEYY
// #define KEYY_PORT	GPIOA
// #define KEYY_PIN	GPIO_PIN_1
// KEY_ID_B   →  电源键
// KEY_ID_L   →  中键
// KEY_ID_R   →  下键
// KEY_ID_N   →  上键
/**
 * @brief 按键ID（与掩码位索引一致）
 */
typedef enum {
    KEY_ID_B = 0,  // SW   -> PA0 (电源键)
    KEY_ID_LEFT,   // KEY_LEFT  -> PC0
    KEY_ID_OK,     // KEY_OK    -> PC1
    KEY_ID_RIGHT,  // KEY_RIGHT -> PC2
    KEY_ID_MAX
} key_id_t;

/**
 * @brief 事件类型
 */
typedef enum {
    KEY_EVT_NONE    = 0,
    KEY_EVT_DOWN    = 1,   // 去抖后稳定按下
    KEY_EVT_UP      = 2,   // 去抖后稳定释放
    KEY_EVT_CLICK   = 3,   // 短按（一次按下->释放，且未触发长按）
    KEY_EVT_LONG    = 4,   // 达到长按阈值触发一次
    KEY_EVT_REPEAT  = 5    // 长按连发周期事件
} key_evt_type_t;

/**
 * @brief 事件对象
 */
typedef struct {
    key_id_t        id;
    key_evt_type_t  type;
} key_event_t;

/**
 * @brief 扫描模式（可用位或"|"组合）
 */
typedef enum {
    KEY_MODE_REPORT_DOWN_UP   = 0x01,   // 上报 DOWN/UP
    KEY_MODE_CLICK_ON_RELEASE = 0x02,   // 释放时若未长按，上报 CLICK
    KEY_MODE_LONG_ONCE        = 0x04,   // 达到阈值上报一次 LONG
    KEY_MODE_REPEAT           = 0x08    // 达到阈值后周期性上报 REPEAT
} key_mode_t;

/**
 * @brief 时序参数（单位：ms），可运行时修改
 */
typedef struct {
    uint16_t debounce_ms;        // 消抖时间，建议 3~20
    uint16_t long_ms;            // 长按判定时间，建议 400~800
    uint16_t repeat_ms;          // 连发间隔，建议 80~200
} key_timing_t;


void Key_Init(void);
bool Key_Scan(key_event_t* out_evt);
uint32_t Key_GetPressedMask(void);
uint32_t Key_GetRawMask(void);

#ifdef __cplusplus
}
#endif
#endif

