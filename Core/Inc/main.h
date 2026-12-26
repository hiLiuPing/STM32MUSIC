/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.h
  * @brief          : Header for main.c file.
  *                   This file contains the common defines of the application.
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

/* Define to prevent recursive inclusion -------------------------------------*/
#ifndef __MAIN_H
#define __MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

/* Includes ------------------------------------------------------------------*/
#include "stm32f4xx_hal.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

/* USER CODE END Includes */

/* Exported types ------------------------------------------------------------*/
/* USER CODE BEGIN ET */

/* USER CODE END ET */

/* Exported constants --------------------------------------------------------*/
/* USER CODE BEGIN EC */

/* USER CODE END EC */

/* Exported macro ------------------------------------------------------------*/
/* USER CODE BEGIN EM */

/* USER CODE END EM */

/* Exported functions prototypes ---------------------------------------------*/
void Error_Handler(void);

/* USER CODE BEGIN EFP */

/* USER CODE END EFP */

/* Private defines -----------------------------------------------------------*/
#define DOWN_Pin GPIO_PIN_2
#define DOWN_GPIO_Port GPIOE
#define PLAY_Pin GPIO_PIN_3
#define PLAY_GPIO_Port GPIOE
#define MUSIC_ON_Pin GPIO_PIN_4
#define MUSIC_ON_GPIO_Port GPIOE
#define UP_Pin GPIO_PIN_5
#define UP_GPIO_Port GPIOE
#define KEY_LEFT_Pin GPIO_PIN_0
#define KEY_LEFT_GPIO_Port GPIOC
#define KEY_OK_Pin GPIO_PIN_1
#define KEY_OK_GPIO_Port GPIOC
#define KEY_RIGHT_Pin GPIO_PIN_2
#define KEY_RIGHT_GPIO_Port GPIOC
#define SW_Pin GPIO_PIN_0
#define SW_GPIO_Port GPIOA
#define LED_R_Pin GPIO_PIN_1
#define LED_R_GPIO_Port GPIOA
#define LED_G_Pin GPIO_PIN_2
#define LED_G_GPIO_Port GPIOA
#define LED_B_Pin GPIO_PIN_3
#define LED_B_GPIO_Port GPIOA
#define SPI1_DC_Pin GPIO_PIN_6
#define SPI1_DC_GPIO_Port GPIOA
#define SPI1_CS_Pin GPIO_PIN_4
#define SPI1_CS_GPIO_Port GPIOC
#define SPI1_RST_Pin GPIO_PIN_5
#define SPI1_RST_GPIO_Port GPIOC
#define BAT_CHG_Pin GPIO_PIN_12
#define BAT_CHG_GPIO_Port GPIOE
#define PWR_IN_Pin GPIO_PIN_13
#define PWR_IN_GPIO_Port GPIOE
#define DAC_CHOOSE_Pin GPIO_PIN_14
#define DAC_CHOOSE_GPIO_Port GPIOE
#define DAC_EN_Pin GPIO_PIN_15
#define DAC_EN_GPIO_Port GPIOE
#define ARM_RST_Pin GPIO_PIN_1
#define ARM_RST_GPIO_Port GPIOD
#define HPEN_Pin GPIO_PIN_3
#define HPEN_GPIO_Port GPIOD
#define DAC_RST_Pin GPIO_PIN_4
#define DAC_RST_GPIO_Port GPIOD
#define PHONE_EN_Pin GPIO_PIN_7
#define PHONE_EN_GPIO_Port GPIOD
#define SYS_CTRL_Pin GPIO_PIN_0
#define SYS_CTRL_GPIO_Port GPIOE
#define CONNECT_Pin GPIO_PIN_1
#define CONNECT_GPIO_Port GPIOE

/* USER CODE BEGIN Private defines */
/* RGB LED PWM pins on TIM2: PA1=CH2(R), PA2=CH3(G), PA3=CH4(B) */
#define LED_R_Pin GPIO_PIN_1
#define LED_R_GPIO_Port GPIOA
#define LED_G_Pin GPIO_PIN_2
#define LED_G_GPIO_Port GPIOA
#define LED_B_Pin GPIO_PIN_3
#define LED_B_GPIO_Port GPIOA
/* USER CODE END Private defines */

#ifdef __cplusplus
}
#endif

#endif /* __MAIN_H */
