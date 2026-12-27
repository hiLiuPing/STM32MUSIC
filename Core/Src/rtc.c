/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    rtc.c
  * @brief   This file provides code for the configuration
  *          of the RTC instances.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "rtc.h"

/* USER CODE BEGIN 0 */
/* RTC 备份寄存器标记：标记有效说明日历已初始化，重启/CubeMX 重新生成后恢复当前时间，
 * 只有备份域掉电（首次上电/VBAT 失电）才使用 CubeMX 默认时间重新初始化。 */
#define RTC_TIME_VALID_REG    RTC_BKP_DR0
#define RTC_TIME_VALID_MAGIC  0x5A5A2026U
/* USER CODE END 0 */

RTC_HandleTypeDef hrtc;

/* RTC init function */
void MX_RTC_Init(void)
{

  /* USER CODE BEGIN RTC_Init 0 */

  /* USER CODE END RTC_Init 0 */

  RTC_TimeTypeDef sTime = {0};
  RTC_DateTypeDef sDate = {0};

  /* USER CODE BEGIN RTC_Init 1 */
  /* 重启前从 RTC 日历快照当前时间，待 CubeMX 默认时间写入后恢复 */
  uint8_t rtc_time_valid = 0U;
  uint8_t saved_hours = 0U, saved_minutes = 0U, saved_seconds = 0U;
  uint8_t saved_weekday = 1U, saved_month = 1U, saved_date = 1U, saved_year = 0U;
  /* USER CODE END RTC_Init 1 */

  /** Initialize RTC Only
  */
  hrtc.Instance = RTC;
  hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
  hrtc.Init.AsynchPrediv = 127;
  hrtc.Init.SynchPrediv = 255;
  hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
  hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
  hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
  if (HAL_RTC_Init(&hrtc) != HAL_OK)
  {
    Error_Handler();
  }

  /* USER CODE BEGIN Check_RTC_BKUP */
  if (HAL_RTCEx_BKUPRead(&hrtc, RTC_TIME_VALID_REG) == RTC_TIME_VALID_MAGIC)
  {
    RTC_TimeTypeDef curTime = {0};
    RTC_DateTypeDef curDate = {0};
    if ((HAL_RTC_GetTime(&hrtc, &curTime, RTC_FORMAT_BIN) == HAL_OK) &&
        (HAL_RTC_GetDate(&hrtc, &curDate, RTC_FORMAT_BIN) == HAL_OK))
    {
      saved_hours = (uint8_t)curTime.Hours;
      saved_minutes = (uint8_t)curTime.Minutes;
      saved_seconds = (uint8_t)curTime.Seconds;
      saved_weekday = (uint8_t)curDate.WeekDay;
      saved_month = (uint8_t)curDate.Month;
      saved_date = (uint8_t)curDate.Date;
      saved_year = (uint8_t)curDate.Year;
      rtc_time_valid = 1U;
    }
  }
  /* USER CODE END Check_RTC_BKUP */

  /** Initialize RTC and set the Time and Date
  */
  sTime.Hours = 0x7;
  sTime.Minutes = 0x30;
  sTime.Seconds = 0x0;
  sTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
  sTime.StoreOperation = RTC_STOREOPERATION_RESET;
  if (HAL_RTC_SetTime(&hrtc, &sTime, RTC_FORMAT_BCD) != HAL_OK)
  {
    Error_Handler();
  }
  sDate.WeekDay = RTC_WEEKDAY_MONDAY;
  sDate.Month = RTC_MONTH_JANUARY;
  sDate.Date = 0x1;
  sDate.Year = 0x26;

  if (HAL_RTC_SetDate(&hrtc, &sDate, RTC_FORMAT_BCD) != HAL_OK)
  {
    Error_Handler();
  }

  /** Enable the WakeUp
  */
  if (HAL_RTCEx_SetWakeUpTimer_IT(&hrtc, 0, RTC_WAKEUPCLOCK_CK_SPRE_16BITS) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN RTC_Init 2 */
  if (rtc_time_valid != 0U)
  {
    /* 备份域仍有效：恢复重启前的日历时间，避免每次重启回到 CubeMX 设置的初始时间 */
    RTC_TimeTypeDef restoreTime = {0};
    RTC_DateTypeDef restoreDate = {0};
    restoreTime.Hours = saved_hours;
    restoreTime.Minutes = saved_minutes;
    restoreTime.Seconds = saved_seconds;
    restoreTime.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
    restoreTime.StoreOperation = RTC_STOREOPERATION_RESET;
    restoreDate.WeekDay = saved_weekday;
    restoreDate.Month = saved_month;
    restoreDate.Date = saved_date;
    restoreDate.Year = saved_year;
    if (HAL_RTC_SetTime(&hrtc, &restoreTime, RTC_FORMAT_BIN) == HAL_OK)
    {
      (void)HAL_RTC_SetDate(&hrtc, &restoreDate, RTC_FORMAT_BIN);
    }
  }
  else
  {
    /* 首次上电或备份域掉电：采用 CubeMX 生成的默认时间，并标记日历有效 */
    (void)HAL_RTCEx_BKUPWrite(&hrtc, RTC_TIME_VALID_REG, RTC_TIME_VALID_MAGIC);
  }
  /* USER CODE END RTC_Init 2 */

}

void HAL_RTC_MspInit(RTC_HandleTypeDef* rtcHandle)
{

  RCC_PeriphCLKInitTypeDef PeriphClkInitStruct = {0};
  if(rtcHandle->Instance==RTC)
  {
  /* USER CODE BEGIN RTC_MspInit 0 */

  /* USER CODE END RTC_MspInit 0 */

  /** Initializes the peripherals clock
  */
    PeriphClkInitStruct.PeriphClockSelection = RCC_PERIPHCLK_RTC;
    PeriphClkInitStruct.RTCClockSelection = RCC_RTCCLKSOURCE_LSE;
    if (HAL_RCCEx_PeriphCLKConfig(&PeriphClkInitStruct) != HAL_OK)
    {
      Error_Handler();
    }

    /* RTC clock enable */
    __HAL_RCC_RTC_ENABLE();

    /* RTC interrupt Init */
    HAL_NVIC_SetPriority(RTC_WKUP_IRQn, 5, 0);
    HAL_NVIC_EnableIRQ(RTC_WKUP_IRQn);
  /* USER CODE BEGIN RTC_MspInit 1 */

  /* USER CODE END RTC_MspInit 1 */
  }
}

void HAL_RTC_MspDeInit(RTC_HandleTypeDef* rtcHandle)
{

  if(rtcHandle->Instance==RTC)
  {
  /* USER CODE BEGIN RTC_MspDeInit 0 */

  /* USER CODE END RTC_MspDeInit 0 */
    /* Peripheral clock disable */
    __HAL_RCC_RTC_DISABLE();

    /* RTC interrupt Deinit */
    HAL_NVIC_DisableIRQ(RTC_WKUP_IRQn);
  /* USER CODE BEGIN RTC_MspDeInit 1 */

  /* USER CODE END RTC_MspDeInit 1 */
  }
}

/* USER CODE BEGIN 1 */

/* USER CODE END 1 */
