/**
  ******************************************************************************
  * @file    dht11.c
  * @brief   DHT11（PC13）非阻塞驱动
  *
  *  时序：主机拉低 20 ms -> 释放总线 -> 传感器应答(80us 低 + 80us 高)
  *        -> 40 位数据，每位 50us 低 + 26~28us(0) / 70us(1) 高
  *  实现：PC13 配置为双边沿 EXTI，DWT->CYCCNT 记录上升沿时刻，
  *        下降沿时算出高电平宽度，>50us 判为 1。
  *        用阶段状态机对齐：先等应答低、再等应答高结束，之后 40 个高电平脉宽即 40 位数据，
  *        因此"释放总线瞬间的上升沿有没有被捕获"不会导致数据错位。
  ******************************************************************************
  */
#include "main.h"
#include "dht11.h"

#define DHT_PORT        GPIOC
#define DHT_PIN         GPIO_PIN_13

#define DHT_POWERUP_MS  2100u   /* 上电等待 */
#define DHT_INTERVAL_MS 2100u   /* 两次通信之间的间隔 */
#define DHT_START_MS    20u     /* 主机拉低时间 */
#define DHT_WAIT_MS     15u     /* 采集窗口，留出 LCD 刷新的余量 */

volatile dht11_data_t g_dht11;

static uint32_t cyc_per_us;              /* 1us 对应的 DWT 周期数 */

static volatile uint32_t rise_cyc;       /* 上升沿时刻 */
static volatile uint8_t  bit_idx;        /* 已收到的数据位数 */
static volatile uint8_t  cap_bits[40];   /* 0/1，2 表示宽度越界 */
static volatile uint8_t  cap_done;
static volatile uint8_t  cap_phase;      /* 见 CAP_* */

/* 采集阶段：按应答时序推进，避免"释放总线时的上升沿是否被捕获"影响位对齐 */
#define CAP_WAIT_LOW   0u   /* 等应答低电平开始（传感器拉低总线） */
#define CAP_WAIT_HIGH  1u   /* 等应答低结束 */
#define CAP_END_HIGH   2u   /* 等应答高结束，之后进入 40 位数据 */
#define CAP_BITS       3u   /* 逐位测量高电平宽度 */

static uint8_t  state;
static uint32_t t_state;

enum { S_POWERUP = 0, S_IDLE, S_LOW, S_WAIT };

/* PC13 切换为开漏输出并拉低，作为起始信号 */
static void dht_pin_output_low(void)
{
    GPIO_InitTypeDef g = {0};
    g.Pin   = DHT_PIN;
    g.Mode  = GPIO_MODE_OUTPUT_OD;
    g.Pull  = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(DHT_PORT, &g);
    HAL_GPIO_WritePin(DHT_PORT, DHT_PIN, GPIO_PIN_RESET);
}

/* PC13 切换为上升/下降沿中断输入（上拉由 R25 与内部上拉共同保证释放时为高） */
static void dht_pin_input_exti(void)
{
    GPIO_InitTypeDef g = {0};
    g.Pin  = DHT_PIN;
    g.Mode = GPIO_MODE_IT_RISING_FALLING;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(DHT_PORT, &g);
}

void DHT11_Init(void)
{
    GPIO_InitTypeDef g = {0};

    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();

    /* 恢复为普通输入，初始化阶段不产生中断 */
    g.Pin  = DHT_PIN;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(DHT_PORT, &g);

    /* DWT 周期计数器，用于微秒级脉宽测量 */
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    DWT->CYCCNT = 0;
    DWT->CTRL  |= DWT_CTRL_CYCCNTENA_Msk;
    cyc_per_us = SystemCoreClock / 1000000u;

    /* EXTI15_10 优先级 1：高于串口与定时器扫描 */
    HAL_NVIC_SetPriority(EXTI15_10_IRQn, 1, 0);
    HAL_NVIC_EnableIRQ(EXTI15_10_IRQn);

    g_dht11.status = DHT11_ERR_TIMEOUT;
    g_dht11.valid  = 0;

    state   = S_POWERUP;
    t_state = HAL_GetTick();
}

void DHT11_EXTI_Handler(void)
{
    uint32_t now  = DWT->CYCCNT;
    uint8_t  high = (HAL_GPIO_ReadPin(DHT_PORT, DHT_PIN) == GPIO_PIN_SET) ? 1u : 0u;

    switch (cap_phase)
    {
    case CAP_WAIT_LOW:
        /* 主机释放后总线先被上拉拉高，随后传感器拉低 80us：只认这个下降沿 */
        if (!high) cap_phase = CAP_WAIT_HIGH;
        break;

    case CAP_WAIT_HIGH:
        /* 应答低电平结束，总线被释放为高 */
        if (high) cap_phase = CAP_END_HIGH;
        break;

    case CAP_END_HIGH:
        /* 80us 应答高电平结束的那一个下降沿不算数据，之后开始收位 */
        if (!high) cap_phase = CAP_BITS;
        break;

    case CAP_BITS:
        if (high)
        {
            rise_cyc = now;                       /* 数据位高电平起点 */
        }
        else if (bit_idx < 40u)
        {
            uint32_t width = now - rise_cyc;
            if (width > 120u * cyc_per_us)      cap_bits[bit_idx] = 2u;   /* 越界 */
            else                                cap_bits[bit_idx] = (width > 50u * cyc_per_us) ? 1u : 0u;
            bit_idx++;
            if (bit_idx >= 40u) cap_done = 1;
        }
        break;

    default:
        cap_phase = CAP_WAIT_LOW;
        break;
    }
}

static void dht_start(void)
{
    bit_idx    = 0;
    cap_done   = 0;
    cap_phase  = CAP_WAIT_LOW;
    for (uint8_t i = 0; i < 40u; i++) cap_bits[i] = 0;

    dht_pin_output_low();
    t_state = HAL_GetTick();
    state   = S_LOW;
}

static void dht_release(void)
{
    __HAL_GPIO_EXTI_CLEAR_IT(DHT_PIN);
    bit_idx   = 0;
    cap_done  = 0;
    cap_phase = CAP_WAIT_LOW;
    dht_pin_input_exti();
    t_state = HAL_GetTick();
    state   = S_WAIT;
}

/* 收齐 40 位后组装、校验、更新 */
static void dht_finish(void)
{
    uint8_t b[5] = {0, 0, 0, 0, 0};
    uint8_t i, ok = 1, sum_ok;

    for (i = 0; i < 40u; i++)
    {
        if (cap_bits[i] > 1u) { ok = 0; }            /* 脉宽越界 */
        b[i >> 3] = (uint8_t)((b[i >> 3] << 1) | (cap_bits[i] & 0x01u));
    }

    sum_ok = (uint8_t)(b[0] + b[1] + b[2] + b[3]) == b[4];

    if (!ok)
    {
        g_dht11.status = DHT11_ERR_RANGE;
        g_dht11.failures++;
    }
    else if (!sum_ok)
    {
        g_dht11.status = DHT11_ERR_SUM;
        g_dht11.failures++;
    }
    else if (b[0] == 0u && b[2] == 0u)
    {
        /* 全 0 通常表示总线没被拉低或器件未接，按超时处理 */
        g_dht11.status = DHT11_ERR_TIMEOUT;
        g_dht11.failures++;
    }
    else
    {
        for (i = 0; i < 5u; i++) g_dht11.raw[i] = b[i];
        g_dht11.humi_int = b[0];
        g_dht11.humi_dec = b[1];
        g_dht11.temp_neg = (b[3] & 0x80u) ? 1u : 0u;
        g_dht11.temp_int = b[2];
        g_dht11.temp_dec = (uint8_t)(b[3] & 0x0Fu);
        g_dht11.status   = DHT11_OK;
        g_dht11.valid    = 1;
        g_dht11.successes++;
    }

    g_dht11.updated++;
    state   = S_IDLE;
    t_state = HAL_GetTick();
}

static void dht_fail(uint8_t code)
{
    /* 失败后把总线放回"释放"状态（输入+上拉），保证两次采集之间总线空闲为高，
       不会因为上一次超时把总线留在输出低电平而让传感器起不来 */
    GPIO_InitTypeDef g = {0};
    g.Pin  = DHT_PIN;
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    HAL_GPIO_Init(DHT_PORT, &g);

    bit_idx   = 0;
    cap_done  = 0;
    cap_phase = CAP_WAIT_LOW;

    g_dht11.status = code;
    g_dht11.failures++;
    g_dht11.updated++;
    state   = S_IDLE;
    t_state = HAL_GetTick();
}

void DHT11_Task(void)
{
    switch (state)
    {
    case S_POWERUP:
        if (HAL_GetTick() - t_state >= DHT_POWERUP_MS)
        {
            state   = S_IDLE;
            t_state = HAL_GetTick();
        }
        break;

    case S_IDLE:
        if (HAL_GetTick() - t_state >= DHT_INTERVAL_MS) dht_start();
        break;

    case S_LOW:
        if (HAL_GetTick() - t_state >= DHT_START_MS) dht_release();
        break;

    case S_WAIT:
        if (cap_done)                                  dht_finish();
        else if (HAL_GetTick() - t_state >= DHT_WAIT_MS) dht_fail(DHT11_ERR_TIMEOUT);
        break;

    default:
        state   = S_IDLE;
        t_state = HAL_GetTick();
        break;
    }
}
