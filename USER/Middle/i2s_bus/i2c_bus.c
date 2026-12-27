#include "i2c_bus.h"
#include "log.h"

/* =========================
 * 内部：I2C 地址统一转换
 * ========================= */
static inline uint16_t I2C_ADDR(uint8_t dev_addr)
{
    return (uint16_t)(dev_addr << 1);
}

/* =========================
 * Lock
 * ========================= */
void I2C_Bus_Lock(I2C_Bus_t *bus)
{
    if (bus == NULL)
        return;

#ifdef USE_FREERTOS
    if (bus->mutex)
    {
        if (xSemaphoreTake(bus->mutex, portMAX_DELAY) == pdTRUE)
            bus->locked = 1U;
    }
    else
    {
        bus->locked = 1U;
    }
#else
    bus->locked = 1U;
#endif
}

void I2C_Bus_Unlock(I2C_Bus_t *bus)
{
    if (bus == NULL || bus->locked == 0U)
        return;

#ifdef USE_FREERTOS
    if (bus->mutex)
    {
        xSemaphoreGive(bus->mutex);
    }
#endif
    bus->locked = 0U;
}

void I2C_Bus_UnlockFromISR(I2C_Bus_t *bus)
{
    if (bus == NULL || bus->locked == 0U)
        return;

#ifdef USE_FREERTOS
    if (bus->mutex)
    {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        xSemaphoreGiveFromISR(bus->mutex, &xHigherPriorityTaskWoken);
        bus->locked = 0U;
        portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
        return;
    }
#endif

    bus->locked = 0U;
}

uint8_t I2C_Bus_IsLocked(const I2C_Bus_t *bus)
{
    if (bus == NULL)
        return 0U;

    return bus->locked;
}

I2C_HandleTypeDef *I2C_Bus_GetHandle(I2C_Bus_t *bus)
{
    if (bus == NULL)
        return NULL;

    return bus->hi2c;
}

/* =========================
 * 总线恢复
 * 从机异常导致 SDA 被拉低或 HAL 状态卡死时：
 * 释放外设 -> GPIO 开漏输出 9 个 SCL 脉冲 -> 生成 STOP -> 重新初始化外设。
 * 仅在任务上下文调用（使用 HAL_Delay / HAL_I2C_DeInit）。
 * ========================= */
static void I2C_RecoverDelay(void)
{
    for (volatile uint32_t i = 0U; i < 400U; i++)
    {
        __NOP();
    }
}

void I2C_Bus_Recover(I2C_Bus_t *bus)
{
    I2C_HandleTypeDef *hi2c;
    GPIO_InitTypeDef gpio = {0};
    uint8_t scl;
    uint8_t sda;
    uint32_t i;

    if (bus == NULL || bus->hi2c == NULL)
        return;

    hi2c = bus->hi2c;

    /* 当前工程仅 I2C1(PB6=SCL, PB7=SDA) */
    if (hi2c->Instance != I2C1)
        return;

    I2C_Bus_Lock(bus);

    /* 释放外设与引脚：状态复位，MspDeInit 关闭 I2C1 时钟并释放 PB6/PB7 */
    (void)HAL_I2C_DeInit(hi2c);

    gpio.Pin = GPIO_PIN_6 | GPIO_PIN_7;
    gpio.Mode = GPIO_MODE_OUTPUT_OD;
    gpio.Pull = GPIO_PULLUP;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    HAL_GPIO_Init(GPIOB, &gpio);

    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6 | GPIO_PIN_7, GPIO_PIN_SET);
    I2C_RecoverDelay();

    /* 9 个 SCL 脉冲，让卡在输出低电平的从机移完当前字节 */
    for (i = 0U; i < 9U; i++)
    {
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_RESET);
        I2C_RecoverDelay();
        HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
        I2C_RecoverDelay();
    }

    /* 生成 STOP：SCL 为高时 SDA 由低变高 */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_RESET);
    I2C_RecoverDelay();
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_6, GPIO_PIN_SET);
    I2C_RecoverDelay();
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_SET);
    I2C_RecoverDelay();

    scl = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_6) == GPIO_PIN_SET) ? 1U : 0U;
    sda = (HAL_GPIO_ReadPin(GPIOB, GPIO_PIN_7) == GPIO_PIN_SET) ? 1U : 0U;

    /* 重新初始化：HAL_I2C_Init 会调用 MspInit 恢复 AF_OD 引脚与 I2C1 时钟。
     * 必须执行：HAL_I2C_DeInit 已关闭 I2C1 时钟并把引脚释放，后续 bit-bang 又把
     * PB6/PB7 配成普通 GPIO；不重新 Init 的话总线永久失效，DAC 静音/音量与
     * 传感器读写都会全部失败。 */
    if (HAL_I2C_Init(hi2c) != HAL_OK)
    {
        log_printf("[I2C] recover reinit fail scl=%u sda=%u\r\n",
                   (unsigned)scl,
                   (unsigned)sda);
    }
    else
    {
        log_printf("[I2C] recover done scl=%u sda=%u\r\n",
                   (unsigned)scl,
                   (unsigned)sda);
    }

    I2C_Bus_Unlock(bus);
}

/* ========================= */
void I2C_Bus_Init(I2C_Bus_t *bus)
{
    if (bus == NULL)
        return;

#ifdef USE_FREERTOS
    if (bus->mutex == NULL)
    {
        bus->mutex = xSemaphoreCreateBinary();
        if (bus->mutex != NULL)
            xSemaphoreGive(bus->mutex);
    }
#endif
    bus->locked = 0U;
}

HAL_StatusTypeDef I2C_IsDeviceReady(I2C_Bus_t *bus, uint8_t dev_addr,
                                    uint32_t trials, uint32_t timeout)
{
    HAL_StatusTypeDef ret;

    if (bus == NULL || bus->hi2c == NULL)
        return HAL_ERROR;

    I2C_Bus_Lock(bus);
    ret = HAL_I2C_IsDeviceReady(bus->hi2c, I2C_ADDR(dev_addr), trials, timeout);
    I2C_Bus_Unlock(bus);
    return ret;
}

HAL_StatusTypeDef I2C_Write_DMA_Start(I2C_Bus_t *bus, uint8_t dev_addr,
                                      uint8_t *data, uint16_t len)
{
    HAL_StatusTypeDef ret;

    if (bus == NULL || bus->hi2c == NULL)
        return HAL_ERROR;

    I2C_Bus_Lock(bus);
    ret = HAL_I2C_Master_Transmit_DMA(bus->hi2c, I2C_ADDR(dev_addr), data, len);
    if (ret != HAL_OK)
        I2C_Bus_Unlock(bus);

    return ret;
}

/* ========================= */
HAL_StatusTypeDef I2C_Write(I2C_Bus_t *bus, uint8_t dev_addr,
                            const uint8_t *data, uint16_t len)
{
    if (bus == NULL || bus->hi2c == NULL)
        return HAL_ERROR;

    I2C_Bus_Lock(bus);

    HAL_StatusTypeDef ret =
        HAL_I2C_Master_Transmit(bus->hi2c,
                                 I2C_ADDR(dev_addr),
                                 (uint8_t *)data,
                                 len,
                                 100);

    I2C_Bus_Unlock(bus);
    return ret;
}

/* ========================= */
HAL_StatusTypeDef I2C_Read(I2C_Bus_t *bus, uint8_t dev_addr,
                           uint8_t *data, uint16_t len)
{
    if (bus == NULL || bus->hi2c == NULL)
        return HAL_ERROR;

    I2C_Bus_Lock(bus);

    HAL_StatusTypeDef ret =
        HAL_I2C_Master_Receive(bus->hi2c,
                                I2C_ADDR(dev_addr),
                                data,
                                len,
                                100);

    I2C_Bus_Unlock(bus);
    return ret;
}

/* ========================= */
HAL_StatusTypeDef I2C_Mem_Write(I2C_Bus_t *bus, uint8_t dev_addr,
                                uint8_t reg, uint8_t *data, uint16_t len)
{
    if (bus == NULL || bus->hi2c == NULL)
        return HAL_ERROR;

    I2C_Bus_Lock(bus);

    HAL_StatusTypeDef ret =
        HAL_I2C_Mem_Write(bus->hi2c,
                          I2C_ADDR(dev_addr),
                          reg,
                          I2C_MEMADD_SIZE_8BIT,
                          data,
                          len,
                          100);

    I2C_Bus_Unlock(bus);
    return ret;
}

/* ========================= */
HAL_StatusTypeDef I2C_Mem_Read(I2C_Bus_t *bus, uint8_t dev_addr,
                               uint8_t reg, uint8_t *data, uint16_t len)
{
    if (bus == NULL || bus->hi2c == NULL)
        return HAL_ERROR;

    I2C_Bus_Lock(bus);

    HAL_StatusTypeDef ret =
        HAL_I2C_Mem_Read(bus->hi2c,
                         I2C_ADDR(dev_addr),
                         reg,
                         I2C_MEMADD_SIZE_8BIT,
                         data,
                         len,
                         100);

    I2C_Bus_Unlock(bus);
    return ret;
}
