/**
  ******************************************************************************
  * @file    seg.c
  * @brief   FSMC NE3 上的 6 位数码管扫描
  *
  *  第 11 章的做法：向 NE3 写 (位码 << 8) | 段码，由锁存器驱动一位。
  *  这里把扫描放到 TIM7 的 1kHz 更新中断里，每位 1ms，一帧 6ms，
  *  主循环只更新要显示的数字，不再用 HAL_Delay 阻塞。
  ******************************************************************************
  */
#include "main.h"
#include "seg.h"

#define SEG_ADDR        0x68000000u
#define SEG_DIGITS      6u

/* 共阳极段码 0..9，0xFF 为全灭 */
static const uint8_t seg_code[10] = {0xC0, 0xF9, 0xA4, 0xB0, 0x99, 0x92, 0x82, 0xF8, 0x80, 0x90};
static const uint8_t bit_code[SEG_DIGITS] = {0xFE, 0xFD, 0xFB, 0xF7, 0xEF, 0xDF};

static volatile uint8_t s_buf[SEG_DIGITS];
static volatile uint8_t s_idx;

void Seg_Init(void)
{
    for (uint8_t i = 0; i < SEG_DIGITS; i++) s_buf[i] = 0u;
    s_idx = 0u;
    *(volatile uint16_t *)SEG_ADDR = 0xFFFFu;
}

void Seg_SetTime(uint8_t hour, uint8_t minute, uint8_t second)
{
    /* 一次性替换 6 位，避免扫描到一半时高低位不一致 */
    __disable_irq();
    s_buf[0] = (uint8_t)(hour / 10u);
    s_buf[1] = (uint8_t)(hour % 10u);
    s_buf[2] = (uint8_t)(minute / 10u);
    s_buf[3] = (uint8_t)(minute % 10u);
    s_buf[4] = (uint8_t)(second / 10u);
    s_buf[5] = (uint8_t)(second % 10u);
    __enable_irq();
}

void Seg_ScanISR(void)
{
    uint8_t d = s_buf[s_idx];
    *(volatile uint16_t *)SEG_ADDR = (uint16_t)(((uint16_t)bit_code[s_idx] << 8) | seg_code[d & 0x0Fu]);
    s_idx = (uint8_t)((s_idx + 1u) % SEG_DIGITS);
}
