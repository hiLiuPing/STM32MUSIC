/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : usbd_storage_if.c
  * @version        : v1.0_Cube
  * @brief          : Memory management layer.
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
#include "usbd_storage_if.h"

/* USER CODE BEGIN INCLUDE */
#include "usb_msc_app.h"
/* USER CODE END INCLUDE */

/* Private define ------------------------------------------------------------*/
#define STORAGE_LUN_NBR                  1

/* USER CODE BEGIN PRIVATE_DEFINES */
#define STORAGE_LUN                      0u
/* 容量由 usb_msc_app 从 SD NAND 实时查询，不使用固定占位值。 */
/* USER CODE END PRIVATE_DEFINES */

/* USER CODE BEGIN INQUIRY_DATA_FS */
/** USB Mass storage Standard Inquiry Data. */
static int8_t STORAGE_Inquirydata_FS[36] = {/* 36 */

  /* LUN 0 */
  0x00,
  0x80,
  0x02,
  0x02,
  31,
  0x00,
  0x00,
  0x00,
  'S', 'T', 'M', '3', '2', ' ', ' ', ' ', /* Manufacturer : 8 bytes */
  'S', 'D', ' ', 'N', 'A', 'N', 'D', ' ', /* Product      : 16 bytes */
  'U', 'D', 'i', 's', 'k', ' ', ' ', ' ',
  '1', '.', '0', '0'                      /* Version      : 4 bytes */
};
/* USER CODE END INQUIRY_DATA_FS */

extern USBD_HandleTypeDef hUsbDeviceFS;

/* USER CODE BEGIN EXPORTED_VARIABLES */

/* USER CODE END EXPORTED_VARIABLES */

static int8_t STORAGE_Init_FS(uint8_t lun);
static int8_t STORAGE_GetCapacity_FS(uint8_t lun, uint32_t *block_num, uint16_t *block_size);
static int8_t STORAGE_IsReady_FS(uint8_t lun);
static int8_t STORAGE_IsWriteProtected_FS(uint8_t lun);
static int8_t STORAGE_Read_FS(uint8_t lun, uint8_t *buf, uint32_t blk_addr, uint16_t blk_len);
static int8_t STORAGE_Write_FS(uint8_t lun, uint8_t *buf, uint32_t blk_addr, uint16_t blk_len);
static int8_t STORAGE_GetMaxLun_FS(void);

/* USER CODE BEGIN PRIVATE_FUNCTIONS_DECLARATION */

/* USER CODE END PRIVATE_FUNCTIONS_DECLARATION */

USBD_StorageTypeDef USBD_Storage_Interface_fops_FS =
{
  STORAGE_Init_FS,
  STORAGE_GetCapacity_FS,
  STORAGE_IsReady_FS,
  STORAGE_IsWriteProtected_FS,
  STORAGE_Read_FS,
  STORAGE_Write_FS,
  STORAGE_GetMaxLun_FS,
  (int8_t *)STORAGE_Inquirydata_FS
};

/* Private functions ---------------------------------------------------------*/
int8_t STORAGE_Init_FS(uint8_t lun)
{
  /* USER CODE BEGIN 2 */
  return (USB_MSC_StorageInit(lun) == 0) ? (int8_t)USBD_OK : (int8_t)USBD_FAIL;
  /* USER CODE END 2 */
}

int8_t STORAGE_GetCapacity_FS(uint8_t lun, uint32_t *block_num, uint16_t *block_size)
{
  /* USER CODE BEGIN 3 */
  return (USB_MSC_StorageCapacity(lun, block_num, block_size) == 0) ?
         (int8_t)USBD_OK : (int8_t)USBD_FAIL;
  /* USER CODE END 3 */
}

int8_t STORAGE_IsReady_FS(uint8_t lun)
{
  /* USER CODE BEGIN 4 */
  return (USB_MSC_StorageIsReady(lun) == 0) ? (int8_t)USBD_OK : (int8_t)USBD_FAIL;
  /* USER CODE END 4 */
}

int8_t STORAGE_IsWriteProtected_FS(uint8_t lun)
{
  /* USER CODE BEGIN 5 */
  (void)lun;
  return (int8_t)USBD_OK;
  /* USER CODE END 5 */
}

int8_t STORAGE_Read_FS(uint8_t lun, uint8_t *buf, uint32_t blk_addr, uint16_t blk_len)
{
  /* USER CODE BEGIN 6 */
  if (lun != STORAGE_LUN || buf == NULL)
  {
    return (int8_t)USBD_FAIL;
  }
  /* 提交给工作任务异步执行，完成后回调 SCSI_CompleteIO */
  return (USB_MSC_StorageRead(lun, buf, blk_addr, blk_len) == 0) ?
         (int8_t)MSC_IO_PENDING : (int8_t)USBD_FAIL;
  /* USER CODE END 6 */
}

int8_t STORAGE_Write_FS(uint8_t lun, uint8_t *buf, uint32_t blk_addr, uint16_t blk_len)
{
  /* USER CODE BEGIN 7 */
  if (lun != STORAGE_LUN || buf == NULL)
  {
    return (int8_t)USBD_FAIL;
  }
  return (USB_MSC_StorageWrite(lun, buf, blk_addr, blk_len) == 0) ?
         (int8_t)MSC_IO_PENDING : (int8_t)USBD_FAIL;
  /* USER CODE END 7 */
}

int8_t STORAGE_GetMaxLun_FS(void)
{
  /* USER CODE BEGIN 8 */
  return (int8_t)(STORAGE_LUN_NBR - 1);
  /* USER CODE END 8 */
}

/* USER CODE BEGIN PRIVATE_FUNCTIONS_IMPLEMENTATION */

/* USER CODE END PRIVATE_FUNCTIONS_IMPLEMENTATION */

/**
  * @}
  */

/**
  * @}
  */
