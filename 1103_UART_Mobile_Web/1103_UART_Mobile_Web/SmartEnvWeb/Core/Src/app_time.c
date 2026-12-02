/**
  ******************************************************************************
  * @file    app_time.c
  * @brief   软件时钟与按键调时
  *
  *  基础版不使用 RTC：秒由 TIM6 1Hz 中断递增，午夜只把时分秒归零，日期保持原值。
  *  按键 PE0/PE1/PE2 为上拉输入 + 下降沿中断，中断里只记录时刻，
  *  消抖与调时都在主循环完成，避免在中断里做长动作。
  ******************************************************************************
  */
#include "main.h"
#include "app_time.h"

#define KEY_DEBOUNCE_MS 20u

static volatile app_time_t s_time;

/* 按键：bit0=PE0(时) bit1=PE1(分) bit2=PE2(秒) */
static volatile uint8_t  s_key_pending;
static volatile uint32_t s_key_tick[3];

static uint8_t weekday_of(uint16_t year, uint8_t month, uint8_t day)
{
    /* 基姆拉尔森公式，仅用于给出初始星期的合理值；基础版不参与校时校验 */
    static const uint8_t t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    uint16_t y = year;
    if (month < 3u) y--;
    uint8_t w = (uint8_t)((y + y / 4u - y / 100u + y / 400u + t[month - 1u] + day) % 7u);
    return (uint8_t)((w == 0u) ? 7u : w);   /* 0=周日 -> 7 */
}

void AppTime_Init(void)
{
    s_time.year    = 2026;
    s_time.month   = 11;
    s_time.day     = 28;
    s_time.hour    = 0;
    s_time.minute  = 0;
    s_time.second  = 0;
    s_time.weekday = weekday_of(2026, 11, 28);
    s_time.version = 0;
    s_key_pending  = 0;
}

void AppTime_Tick1Hz(void)
{
    if (++s_time.second >= 60u)
    {
        s_time.second = 0;
        if (++s_time.minute >= 60u)
        {
            s_time.minute = 0;
            if (++s_time.hour >= 24u)
            {
                s_time.hour = 0;      /* 日期不自动进位，属基础版功能边界 */
            }
        }
    }
    s_time.version++;
}

void AppTime_SetDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t weekday,
                         uint8_t hour, uint8_t minute, uint8_t second)
{
    /* 七个字段必须整体生效，短暂屏蔽 TIM6 更新中断即可，不关全局中断 */
    NVIC_DisableIRQ(TIM6_DAC_IRQn);

    s_time.year    = year;
    s_time.month   = month;
    s_time.day     = day;
    s_time.weekday = weekday;
    s_time.hour    = hour;
    s_time.minute  = minute;
    s_time.second  = second;
    s_time.version++;

    NVIC_EnableIRQ(TIM6_DAC_IRQn);
}

void AppTime_Snapshot(app_time_t *out)
{
    __disable_irq();
    *out = *(app_time_t *)&s_time;
    __enable_irq();
}

void AppKey_EdgeISR(uint16_t pin)
{
    uint8_t idx;
    if      (pin == GPIO_PIN_0) idx = 0;
    else if (pin == GPIO_PIN_1) idx = 1;
    else if (pin == GPIO_PIN_2) idx = 2;
    else return;

    s_key_tick[idx] = HAL_GetTick();
    s_key_pending  |= (uint8_t)(1u << idx);
}

static void adjust(uint8_t idx)
{
    switch (idx)
    {
    case 0:  s_time.hour   = (uint8_t)((s_time.hour   + 1u) % 24u); break;
    case 1:  s_time.minute = (uint8_t)((s_time.minute + 1u) % 60u); break;
    default: s_time.second = (uint8_t)((s_time.second + 1u) % 60u); break;
    }
    s_time.version++;
}

void AppTime_Task(void)
{
    static const uint16_t pins[3] = {GPIO_PIN_0, GPIO_PIN_1, GPIO_PIN_2};

    for (uint8_t i = 0; i < 3u; i++)
    {
        if (s_key_pending & (1u << i))
        {
            if (HAL_GetTick() - s_key_tick[i] >= KEY_DEBOUNCE_MS)
            {
                s_key_pending &= (uint8_t)~(1u << i);
                /* 20ms 后仍为低电平才认为是一次有效按下 */
                if (HAL_GPIO_ReadPin(GPIOE, pins[i]) == GPIO_PIN_RESET) adjust(i);
            }
        }
    }
}
