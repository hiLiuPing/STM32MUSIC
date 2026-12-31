/*
 * STM32F407 STOP 模式低功耗 BSP。
 *
 * STOP 期间：内核时钟停止，PLL/HSI 关闭，SRAM/寄存器保持，RTC（LSE）与 EXTI 继续工作。
 * 唤醒源：RTC 唤醒定时器 1Hz（EXTI22）与按键下降沿 EXTI0/1/2（PC0/PC1/PC2）。
 * 注意：SW(PA0) 与 PC0 共用 EXTI0，不能同时配置为边沿唤醒，SW 由 RTC 中断轮询兜底（STOP 期间约 25Hz）。
 */
#include "low_power_bsp.h"

#include "main.h"
#include "FreeRTOS.h"
#include "task.h"

#define LP_KEY_EXTI_MASK        (GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2)
#define LP_RTC_EXTI_LINE        (1UL << 22)

static volatile bool     s_key_wake;
static uint32_t          s_iser[3];
static uint32_t          s_systick_ctrl;

static void lp_clock_restore(void)
{
    uint32_t timeout;

    /* STOP 唤醒后系统时钟为 HSI，这里恢复到 168MHz：HSE(8MHz)/PLLM=4 -> 2MHz，
     * PLLN=168 -> 336MHz VCO，PLLP=2 -> 168MHz，PLLQ=7 -> 48MHz；
     * HCLK/1、PCLK1/4、PCLK2/2，FLASH 5WS（与 SystemClock_Config 一致）。 */
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

    RCC->CR |= RCC_CR_HSEON;
    while ((RCC->CR & RCC_CR_HSERDY) == 0U)
    {
    }

    /* 修改 PLLCFGR 前必须同时关闭主 PLL 与 PLLI2S 并等待锁定标志清除 */
    RCC->CR &= ~(RCC_CR_PLLON | RCC_CR_PLLI2SON);
    timeout = 0xFFFFFU;
    while ((((RCC->CR & RCC_CR_PLLRDY) != 0U) || ((RCC->CR & RCC_CR_PLLI2SRDY) != 0U)) &&
           (timeout > 0U))
    {
        timeout--;
    }

    RCC->CFGR = (RCC->CFGR & ~(RCC_CFGR_HPRE | RCC_CFGR_PPRE1 | RCC_CFGR_PPRE2 | RCC_CFGR_SW))
                | RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE1_DIV4 | RCC_CFGR_PPRE2_DIV2
                | RCC_CFGR_SW_HSI;

    RCC->PLLCFGR = RCC_PLLCFGR_PLLSRC_HSE
                 | (4U << RCC_PLLCFGR_PLLM_Pos)
                 | (168U << RCC_PLLCFGR_PLLN_Pos)
                 | (0U << RCC_PLLCFGR_PLLP_Pos)
                 | (7U << RCC_PLLCFGR_PLLQ_Pos);

    /* 切到 168MHz 前先把 FLASH 等待周期提到 5WS */
    FLASH->ACR = (FLASH->ACR & ~FLASH_ACR_LATENCY) | FLASH_ACR_LATENCY_5WS;

    RCC->CR |= RCC_CR_PLLON;
    while ((RCC->CR & RCC_CR_PLLRDY) == 0U)
    {
    }

    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
    while ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL)
    {
    }

    /* 恢复 PLLI2S（I2S2/I2S3 的内核时钟源）：STOP 期间 PLLI2S 停止，
     * 保留原 PLLI2SN/PLLI2SR（由 audio_i2s_bsp 按采样率动态配置）重新使能并等待锁定。 */
    RCC->CR |= RCC_CR_PLLI2SON;
    timeout = 0xFFFFFU;
    while (((RCC->CR & RCC_CR_PLLI2SRDY) == 0U) && (timeout > 0U))
    {
        timeout--;
    }

    SystemCoreClock = HAL_RCC_GetSysClockFreq();
}

static void lp_gpio_exti_config(bool enable)
{
    GPIO_InitTypeDef init = {0};

    __HAL_RCC_SYSCFG_CLK_ENABLE();
    init.Pin = LP_KEY_EXTI_MASK;
    if (enable)
    {
        init.Mode = GPIO_MODE_IT_FALLING;
        init.Pull = GPIO_PULLUP;
    }
    else
    {
        init.Mode = GPIO_MODE_INPUT;
        init.Pull = GPIO_PULLUP;
    }
    HAL_GPIO_Init(GPIOC, &init);

    if (enable)
    {
        __HAL_GPIO_EXTI_CLEAR_IT(GPIO_PIN_0 | GPIO_PIN_1 | GPIO_PIN_2);
        HAL_NVIC_SetPriority(EXTI0_IRQn, 5U, 0U);
        HAL_NVIC_SetPriority(EXTI1_IRQn, 5U, 0U);
        HAL_NVIC_SetPriority(EXTI2_IRQn, 5U, 0U);
        HAL_NVIC_EnableIRQ(EXTI0_IRQn);
        HAL_NVIC_EnableIRQ(EXTI1_IRQn);
        HAL_NVIC_EnableIRQ(EXTI2_IRQn);
    }
    else
    {
        EXTI->IMR &= ~LP_KEY_EXTI_MASK;
        EXTI->PR = LP_KEY_EXTI_MASK;
        HAL_NVIC_DisableIRQ(EXTI0_IRQn);
        HAL_NVIC_DisableIRQ(EXTI1_IRQn);
        HAL_NVIC_DisableIRQ(EXTI2_IRQn);
        NVIC_ClearPendingIRQ(EXTI0_IRQn);
        NVIC_ClearPendingIRQ(EXTI1_IRQn);
        NVIC_ClearPendingIRQ(EXTI2_IRQn);
    }
}

void LowPower_BspStopBegin(void)
{
    uint32_t i;

    s_key_wake = false;

    /* 先保存并使能状态：关闭所有外设中断与 SysTick 中断（需在配置按键 EXTI 之前保存，
     * 避免把临时启用的 EXTI0/1/2 记入快照，导致退出后残留使能）。 */
    for (i = 0U; i < 3U; i++)
    {
        s_iser[i] = NVIC->ISER[i];
        NVIC->ICER[i] = 0xFFFFFFFFUL;
    }
    for (i = 0U; i < 3U; i++)
    {
        NVIC->ICPR[i] = 0xFFFFFFFFUL;
    }
    s_systick_ctrl = SysTick->CTRL;
    SysTick->CTRL &= ~SysTick_CTRL_TICKINT_Msk;

    /* 按键 PC0/PC1/PC2 配为下降沿 EXTI 唤醒源 */
    lp_gpio_exti_config(true);

    /* 使能唤醒中断：RTC 1Hz（EXTI22）与按键 EXTI0/1/2 */
    NVIC_EnableIRQ(RTC_WKUP_IRQn);
    NVIC_EnableIRQ(EXTI0_IRQn);
    NVIC_EnableIRQ(EXTI1_IRQn);
    NVIC_EnableIRQ(EXTI2_IRQn);

    EXTI->PR = LP_KEY_EXTI_MASK;
    EXTI->PR = LP_RTC_EXTI_LINE;
    PWR->CR |= PWR_CR_CWUF;
    __DSB();
}

void LowPower_BspStopWait(void)
{
    /* 清唤醒标志与残留 EXTI 挂起，避免误唤醒 */
    PWR->CR |= PWR_CR_CWUF;
    EXTI->PR = LP_KEY_EXTI_MASK;
    EXTI->PR = LP_RTC_EXTI_LINE;
    __DSB();
    __ISB();

    HAL_PWR_EnterSTOPMode(PWR_LOWPOWERREGULATOR_ON, PWR_STOPENTRY_WFI);

    /* 唤醒后系统运行在 HSI；再次进入 STOP 前无需恢复 PLL（由 End 统一恢复） */
}

void LowPower_BspStopEnd(void)
{
    uint32_t i;

    __disable_irq();
    lp_clock_restore();

    /* 还原按键 GPIO/EXTI 与 NVIC/SysTick 使能：先全清再按快照恢复，避免残留期间启用的中断 */
    lp_gpio_exti_config(false);
    for (i = 0U; i < 3U; i++)
    {
        NVIC->ICER[i] = 0xFFFFFFFFUL;
    }
    for (i = 0U; i < 3U; i++)
    {
        NVIC->ICPR[i] = 0xFFFFFFFFUL;
    }
    for (i = 0U; i < 3U; i++)
    {
        NVIC->ISER[i] = s_iser[i];
    }
    SysTick->CTRL = (SysTick->CTRL & ~SysTick_CTRL_TICKINT_Msk)
                    | (s_systick_ctrl & SysTick_CTRL_TICKINT_Msk);
    PWR->CR |= PWR_CR_CWUF;
    s_key_wake = false;
    __enable_irq();
}

bool LowPower_BspStopKeyWakePending(void)
{
    return s_key_wake;
}

bool LowPower_BspStopAnyKeyPressed(void)
{
    if (HAL_GPIO_ReadPin(SW_GPIO_Port, SW_Pin) == GPIO_PIN_RESET)
    {
        return true;
    }
    if (HAL_GPIO_ReadPin(KEY_LEFT_GPIO_Port, KEY_LEFT_Pin) == GPIO_PIN_RESET)
    {
        return true;
    }
    if (HAL_GPIO_ReadPin(KEY_OK_GPIO_Port, KEY_OK_Pin) == GPIO_PIN_RESET)
    {
        return true;
    }
    if (HAL_GPIO_ReadPin(KEY_RIGHT_GPIO_Port, KEY_RIGHT_Pin) == GPIO_PIN_RESET)
    {
        return true;
    }
    return false;
}

/* 按键 EXTI 中断：清挂起并置唤醒标志（仅 STOP 期间配置使能） */
void EXTI0_IRQHandler(void)
{
    if ((EXTI->PR & GPIO_PIN_0) != 0U)
    {
        EXTI->PR = GPIO_PIN_0;
        s_key_wake = true;
    }
}

void EXTI1_IRQHandler(void)
{
    if ((EXTI->PR & GPIO_PIN_1) != 0U)
    {
        EXTI->PR = GPIO_PIN_1;
        s_key_wake = true;
    }
}

void EXTI2_IRQHandler(void)
{
    if ((EXTI->PR & GPIO_PIN_2) != 0U)
    {
        EXTI->PR = GPIO_PIN_2;
        s_key_wake = true;
    }
}
