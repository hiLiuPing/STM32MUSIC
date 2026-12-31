#include "audio_i2s_bsp.h"

#include <string.h>

#include "main.h"
#include "i2s.h"
#include "log.h"

/* CubeMX 生成的 SPI2_TX DMA 句柄（i2s.c），stm32f4xx_it.c 的
 * DMA1_Stream4_IRQHandler 也调用 HAL_DMA_IRQHandler(&hdma_spi2_tx)，
 * 这里复用同一个句柄，避免重复定义中断函数和中断派发到旧句柄。 */
extern DMA_HandleTypeDef hdma_spi2_tx;

/* 32bit I2S 循环缓冲：每个半区 1024 个立体声帧 * 4 半字 = 4096 半字（8KB），
 * 两半区共 16KB。放在 SRAM1(.bss)，DMA1 可访问（不能放 CCM）。 */
static uint16_t s_pcm_buf[2][AUDIO_BSP_HALFWORDS_PER_HALF];

static DMA_HandleTypeDef *s_hdma = NULL;
static bool s_inited = false;
static bool s_running = false;
static uint32_t s_rate = 0U;
static uint32_t s_dma_error_count = 0U;
static uint32_t s_underrun_count = 0U;
static uint32_t s_half_isr_count = 0U;
static uint32_t s_full_isr_count = 0U;
static uint32_t s_isr_ignored_count = 0U;

static const int16_t s_sine32[32] = {
    0, 6383, 12539, 18204, 23170, 27245, 30273, 32137,
    32767, 32137, 30273, 27245, 23170, 18204, 12539, 6383,
    0, -6383, -12539, -18204, -23170, -27245, -30273, -32137,
    -32767, -32137, -30273, -27245, -23170, -18204, -12539, -6383
};

/* ================================================================ DMA 回调 */
static void dma_tx_half_cplt(DMA_HandleTypeDef *hdma)
{
    (void)hdma;
    /* DMA 已停止（切歌/暂停重建）后不再向 AudioTask 投递半区通知 */
    if (!s_running)
    {
        s_isr_ignored_count++;
        return;
    }
    s_half_isr_count++;
    AudioBsp_DmaHalfIsr();
}

static void dma_tx_cplt(DMA_HandleTypeDef *hdma)
{
    (void)hdma;
    if (!s_running)
    {
        s_isr_ignored_count++;
        return;
    }
    s_full_isr_count++;
    AudioBsp_DmaFullIsr();
}

static void dma_tx_error(DMA_HandleTypeDef *hdma)
{
    (void)hdma;
    s_dma_error_count++;
    audio_log_printf("[AUDIO] dma tx error\r\n");
}

/* ================================================================ PLLI2S 配置 */
/*
 * PLLI2S: VCO 输入 = HSE/PLLM = 2MHz，I2SxCLK = 2MHz * N / R（R=2）。
 *  - N=172 -> 172MHz：48k 族（48k/32k/24k/16k/8k）最准，48k 实际 47991Hz（-0.019%）。
 *  - N=206 -> 206MHz：44.1k 族（44.1k/22.05k/11.025k）最准，44.1k 实际 44092.5Hz（-0.017%）；
 *    VCO=2MHz*206=412MHz，在 192~432MHz 合法范围内（旧 N=170 实际 44271Hz，偏快 0.39%）。
 * 本板 ES9018K2M 的 XI 使用独立外部时钟，STM32 只输出 BCLK/WS/SD，不输出 MCLK。
 * 仅在目标 N 与当前不同且 I2S 已停止时切换，避免无谓扰动时钟。
 */
static int bsp_set_plli2s(uint32_t n, uint32_t r)
{
    uint32_t timeout;
    uint32_t cur_n;
    uint32_t cur_r;

    cur_n = (RCC->PLLI2SCFGR & RCC_PLLI2SCFGR_PLLI2SN) >> RCC_PLLI2SCFGR_PLLI2SN_Pos;
    cur_r = (RCC->PLLI2SCFGR & RCC_PLLI2SCFGR_PLLI2SR) >> RCC_PLLI2SCFGR_PLLI2SR_Pos;
    if (cur_n == n && cur_r == r)
    {
        return 0;
    }

    __HAL_I2S_DISABLE(&hi2s2);
    __HAL_RCC_PLLI2S_DISABLE();

    timeout = 0xFFFFFU;
    while (__HAL_RCC_GET_FLAG(RCC_FLAG_PLLI2SRDY) != RESET && timeout > 0U)
    {
        timeout--;
    }
    if (timeout == 0U)
    {
        return -1;
    }

    /* I2S 时钟源选择 PLLI2S */
    CLEAR_BIT(RCC->CFGR, RCC_CFGR_I2SSRC);
    MODIFY_REG(RCC->PLLI2SCFGR,
               (RCC_PLLI2SCFGR_PLLI2SN | RCC_PLLI2SCFGR_PLLI2SR),
               ((n << RCC_PLLI2SCFGR_PLLI2SN_Pos) | (r << RCC_PLLI2SCFGR_PLLI2SR_Pos)));

    __HAL_RCC_PLLI2S_ENABLE();
    timeout = 0xFFFFFU;
    while (__HAL_RCC_GET_FLAG(RCC_FLAG_PLLI2SRDY) == RESET && timeout > 0U)
    {
        timeout--;
    }
    if (timeout == 0U)
    {
        return -1;
    }
    return 0;
}

static uint32_t bsp_plli2s_n_for_rate(uint32_t rate)
{
    switch (rate)
    {
    case 44100U:
    case 22050U:
    case 11025U:
        return 206U;
    default:
        return 172U;
    }
}

static bool bsp_is_supported_rate(uint32_t rate)
{
    switch (rate)
    {
    case 8000U:
    case 11025U:
    case 12000U:
    case 16000U:
    case 22050U:
    case 24000U:
    case 32000U:
    case 44100U:
    case 48000U:
        return true;
    default:
        return false;
    }
}

/* ================================================================ 对外接口 */
int AudioBsp_Init(void)
{
    GPIO_InitTypeDef gpio = {0};

    if (s_inited)
    {
        return 0;
    }

    memset(s_pcm_buf, 0, sizeof(s_pcm_buf));

    __HAL_RCC_DMA1_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    /* 三线 I2S2 引脚：PC3=SD，PB10=CK，PB12=WS。
     * CubeMX 生成的是 LOW 速度，这里统一提升到 VERY_HIGH（BCLK ~3MHz）。
     * 不使用 MCK 输出，PC6 保持复位默认状态、不驱动（DAC XI 由独立晶振提供）。 */
    gpio.Mode = GPIO_MODE_AF_PP;
    gpio.Pull = GPIO_NOPULL;
    gpio.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
    gpio.Alternate = GPIO_AF5_SPI2;

    gpio.Pin = GPIO_PIN_3;
    HAL_GPIO_Init(GPIOC, &gpio);

    gpio.Pin = GPIO_PIN_10 | GPIO_PIN_12;
    HAL_GPIO_Init(GPIOB, &gpio);

    /* 复用 CubeMX 的 SPI2_TX DMA 句柄。配置已经在 CubeMX 生成代码中统一为
       HALFWORD；这里不再对正在关联的 DMA 句柄重复 HAL_DMA_Init。 */
    s_hdma = &hdma_spi2_tx;
    if (s_hdma->Instance != DMA1_Stream4 ||
        s_hdma->Init.Channel != DMA_CHANNEL_0 ||
        s_hdma->Init.Direction != DMA_MEMORY_TO_PERIPH ||
        s_hdma->Init.PeriphDataAlignment != DMA_PDATAALIGN_HALFWORD ||
        s_hdma->Init.MemDataAlignment != DMA_MDATAALIGN_HALFWORD ||
        s_hdma->Init.Mode != DMA_CIRCULAR)
    {
        audio_log_printf("[AUDIO] dma config mismatch (need stream4/ch0/circular/halfword)\r\n");
        return -2;
    }
    s_hdma->XferHalfCpltCallback = dma_tx_half_cplt;
    s_hdma->XferCpltCallback = dma_tx_cplt;
    s_hdma->XferErrorCallback = dma_tx_error;

    /* 确保 I2S 句柄的 hdmatx 指向同一句柄（由 CubeMX MspInit 的 __HAL_LINKDMA 设置） */
    hi2s2.hdmatx = s_hdma;

    /* 优先级数值 >= configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY(5)，可安全调用 FreeRTOS FromISR API */
    HAL_NVIC_SetPriority(DMA1_Stream4_IRQn, 6, 0);
    HAL_NVIC_EnableIRQ(DMA1_Stream4_IRQn);

    s_inited = true;
    audio_log_printf("[AUDIO] i2s bsp init ok (i2s2 32bit Philips, CPOL low, external XI, MCK off, dma halfword)\r\n");
    return 0;
}

int AudioBsp_Config(uint32_t sample_rate_hz)
{
    uint32_t n;
    uint32_t div;
    uint32_t odd;

    if (!s_inited)
    {
        return -1;
    }
    if (!bsp_is_supported_rate(sample_rate_hz))
    {
        audio_log_printf("[AUDIO] unsupported sample rate=%lu\r\n",
                   (unsigned long)sample_rate_hz);
        return -1;
    }
    if (sample_rate_hz == 0U)
    {
        return -1;
    }

    if (s_running)
    {
        AudioBsp_Stop();
    }

    n = bsp_plli2s_n_for_rate(sample_rate_hz);
    if (bsp_set_plli2s(n, 2U) != 0)
    {
        audio_log_printf("[AUDIO] plli2s config failed\r\n");
        return -2;
    }

    hi2s2.Instance = SPI2;
    hi2s2.Init.Mode = I2S_MODE_MASTER_TX;
    hi2s2.Init.Standard = I2S_STANDARD_PHILIPS;
    hi2s2.Init.DataFormat = I2S_DATAFORMAT_32B;
    /* 仅三线 I2S 输出，MCK 不发（DAC XI 自带独立晶振） */
    hi2s2.Init.MCLKOutput = I2S_MCLKOUTPUT_DISABLE;
    hi2s2.Init.AudioFreq = sample_rate_hz;
    /* Philips I2S：发送端在下降沿更新，DAC 在上升沿锁存。 */
    hi2s2.Init.CPOL = I2S_CPOL_LOW;
    hi2s2.Init.ClockSource = I2S_CLOCK_PLL;
    hi2s2.Init.FullDuplexMode = I2S_FULLDUPLEXMODE_DISABLE;

    /* 重启前对 SPI2 做一次外设级复位：清空上次播放中途停止时可能残留在
     * TX 缓冲/移位寄存器里的半字，避免新流出现 16bit 相位偏移（几乎无声）。 */
    __HAL_RCC_SPI2_FORCE_RESET();
    __HAL_RCC_SPI2_RELEASE_RESET();

    if (HAL_I2S_Init(&hi2s2) != HAL_OK)
    {
        audio_log_printf("[AUDIO] i2s init failed rate=%lu\r\n", (unsigned long)sample_rate_hz);
        return -3;
    }

    div = hi2s2.Instance->I2SPR & 0xFFU;
    odd = (hi2s2.Instance->I2SPR >> 8) & 0x01U;
    {
        uint32_t i2sclk = HAL_RCCEx_GetPeriphCLKFreq(RCC_PERIPHCLK_I2S);
        uint64_t denom = (uint64_t)(2U * div + odd);
        uint32_t fs = 0U;
        if (denom > 0U)
        {
            /* 32-bit Philips I2S has a 64-bit stereo frame when MCK is off. */
            fs = (uint32_t)((uint64_t)i2sclk / (64ULL * denom));
        }
        audio_log_printf("[I2S] cfg rate=%lu N=%lu div=%lu odd=%lu fs=%lu clk=%lu\r\n",
                   (unsigned long)sample_rate_hz, (unsigned long)n,
                   (unsigned long)div, (unsigned long)odd,
                   (unsigned long)fs, (unsigned long)i2sclk);
        audio_log_printf("[I2S] cfg regs cfgr=%08lX spr=%08lX cr2=%08lX sr=%08lX\r\n",
                   (unsigned long)SPI2->I2SCFGR, (unsigned long)SPI2->I2SPR,
                   (unsigned long)SPI2->CR2, (unsigned long)SPI2->SR);
    }

    s_rate = sample_rate_hz;
    return 0;
}

int AudioBsp_Start(void)
{
    if (!s_inited || s_hdma == NULL || s_rate == 0U)
    {
        return -1;
    }
    if (s_running)
    {
        AudioBsp_Stop();
    }

    if (s_hdma->State != HAL_DMA_STATE_READY)
    {
        if (s_hdma->State == HAL_DMA_STATE_BUSY)
        {
            (void)HAL_DMA_Abort(s_hdma);
        }
        if (s_hdma->State != HAL_DMA_STATE_READY)
        {
            /* 极端情况下（上次 Abort 超时）强制回到可启动状态，避免切歌后
             * Start 永久返回 HAL_BUSY 导致无声 */
            audio_log_printf("[AUDIO] dma state=%u force ready\r\n", (unsigned)s_hdma->State);
            CLEAR_BIT(s_hdma->Instance->CR, DMA_SxCR_EN);
            s_hdma->Lock = HAL_UNLOCKED;
            s_hdma->State = HAL_DMA_STATE_READY;
        }
    }

    /* 循环 DMA 总长 = 两个半区：8192 个半字（16384 字节）。
     * 半传输中断(4096)对应半区 0 播完，全传输中断(8192)对应半区 1 播完。
     * 先启动 DMA，再开 TXDMAEN 与 I2S，避免 I2S 先使能时空转。 */
    if (HAL_DMA_Start_IT(s_hdma,
                         (uint32_t)&s_pcm_buf[0][0],
                         (uint32_t)&SPI2->DR,
                         (uint32_t)(AUDIO_BSP_HALFWORDS_PER_HALF * 2U)) != HAL_OK)
    {
        audio_log_printf("[AUDIO] dma start failed state=%u\r\n", (unsigned)s_hdma->State);
        return -2;
    }

    __HAL_I2S_CLEAR_UDRFLAG(&hi2s2);
    SET_BIT(SPI2->CR2, SPI_CR2_TXDMAEN);
    __HAL_I2S_ENABLE(&hi2s2);

    s_running = true;
    audio_log_printf("[I2S] start ndtr=%lu cr=%08lX cfgr=%08lX sr=%08lX\r\n",
               (unsigned long)s_hdma->Instance->NDTR,
               (unsigned long)s_hdma->Instance->CR,
               (unsigned long)SPI2->I2SCFGR,
               (unsigned long)SPI2->SR);
    audio_log_printf("[I2S] start cr2=%08lX spr=%08lX m0ar=%08lX\r\n",
               (unsigned long)SPI2->CR2,
               (unsigned long)SPI2->I2SPR,
               (unsigned long)s_hdma->Instance->M0AR);
    return 0;
}

void AudioBsp_Stop(void)
{
    uint32_t pre_state;
    uint32_t pre_ndtr;
    uint32_t pre_cr;
    HAL_StatusTypeDef abort_rc = HAL_OK;

    if (!s_inited || s_hdma == NULL)
    {
        return;
    }

    /* 先置运行标志，阻止停止过程中残留的 DMA 中断向 AudioTask 投递半区通知 */
    s_running = false;
    pre_state = (uint32_t)s_hdma->State;
    pre_ndtr = (uint32_t)s_hdma->Instance->NDTR;
    pre_cr = (uint32_t)s_hdma->Instance->CR;
    audio_log_printf("[I2S] stop pre st=%lu ndtr=%lu cr=%08lX sr=%08lX cfgr=%08lX\r\n",
               (unsigned long)pre_state, (unsigned long)pre_ndtr,
               (unsigned long)pre_cr, (unsigned long)SPI2->SR,
               (unsigned long)SPI2->I2SCFGR);

    CLEAR_BIT(SPI2->CR2, SPI_CR2_TXDMAEN);
    __HAL_I2S_DISABLE(&hi2s2);
    if (s_hdma->State == HAL_DMA_STATE_BUSY)
    {
        abort_rc = HAL_DMA_Abort(s_hdma);
    }
    if (s_hdma->State != HAL_DMA_STATE_READY)
    {
        CLEAR_BIT(s_hdma->Instance->CR, DMA_SxCR_EN);
        s_hdma->Lock = HAL_UNLOCKED;
        s_hdma->State = HAL_DMA_STATE_READY;
    }
    __HAL_I2S_CLEAR_UDRFLAG(&hi2s2);
    audio_log_printf("[I2S] stop post st=%lu ndtr=%lu cr=%08lX cr2=%08lX abort=%d\r\n",
               (unsigned long)s_hdma->State,
               (unsigned long)s_hdma->Instance->NDTR,
               (unsigned long)s_hdma->Instance->CR,
               (unsigned long)SPI2->CR2,
               (int)abort_rc);
}

bool AudioBsp_IsRunning(void)
{
    return s_running;
}

uint16_t *AudioBsp_GetBuffer(uint8_t half)
{
    return s_pcm_buf[half & 1U];
}

void AudioBsp_PollErrors(void)
{
    if (!s_inited)
    {
        return;
    }
    if ((SPI2->SR & I2S_FLAG_UDR) != 0U)
    {
        s_underrun_count++;
        __HAL_I2S_CLEAR_UDRFLAG(&hi2s2);
        audio_log_printf("[AUDIO] i2s underrun count=%lu\r\n",
                   (unsigned long)s_underrun_count);
    }
}

uint32_t AudioBsp_GetDmaErrorCount(void)
{
    return s_dma_error_count;
}

uint32_t AudioBsp_GetUnderrunCount(void)
{
    return s_underrun_count;
}

uint32_t AudioBsp_GetHalfIsrCount(void)
{
    return s_half_isr_count;
}

uint32_t AudioBsp_GetFullIsrCount(void)
{
    return s_full_isr_count;
}

uint32_t AudioBsp_GetIsrIgnoredCount(void)
{
    return s_isr_ignored_count;
}

static int16_t test_sine_sample(uint32_t phase)
{
    return s_sine32[phase >> 27U];
}

void AudioBsp_FillTestPattern(uint8_t pattern, uint32_t sample_rate_hz)
{
    uint32_t half;
    uint32_t i;
    uint32_t phase_l = 0U;
    uint32_t phase_r = 0U;
    uint32_t step_l;
    uint32_t step_r;

    if (sample_rate_hz == 0U)
    {
        sample_rate_hz = 48000U;
    }
    step_l = (uint32_t)(((uint64_t)1000U << 32U) / sample_rate_hz);
    step_r = (uint32_t)(((uint64_t)440U << 32U) / sample_rate_hz);

    for (half = 0U; half < 2U; half++)
    {
        uint16_t *dst = s_pcm_buf[half];
        for (i = 0U; i < AUDIO_BSP_SAMPLES_PER_CH; i++)
        {
            int16_t left;
            int16_t right;
            uint16_t *p = &dst[i * AUDIO_BSP_HALFWORDS_PER_SAMPLE];

            if (pattern == AUDIO_BSP_TEST_PATTERN_EDGES)
            {
                static const uint16_t edge_values[4] = {0x0000U, 0x7FFFU, 0x8000U, 0xFFFFU};
                left = (int16_t)edge_values[i & 3U];
                right = (int16_t)edge_values[(i + 1U) & 3U];
            }
            else if (pattern == AUDIO_BSP_TEST_PATTERN_SILENCE)
            {
                left = 0;
                right = 0;
            }
            else
            {
                left = test_sine_sample(phase_l);
                right = (pattern == AUDIO_BSP_TEST_PATTERN_SINE_LR)
                            ? test_sine_sample(phase_r)
                            : 0;
                phase_l += step_l;
                phase_r += step_r;
            }

            p[0] = (uint16_t)left;
            p[1] = 0U;
            p[2] = (uint16_t)right;
            p[3] = 0U;
        }
    }
}
