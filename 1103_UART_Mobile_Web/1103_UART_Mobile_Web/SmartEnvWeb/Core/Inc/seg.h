/**
  ******************************************************************************
  * @file    seg.h
  * @brief   FSMC NE3 数码管显示（6 位，TIM7 每 1ms 扫描一位）
  ******************************************************************************
  */
#ifndef __SEG_H
#define __SEG_H

#include <stdint.h>

void Seg_Init(void);                                  /* 清空显示 */
void Seg_SetTime(uint8_t hour, uint8_t minute, uint8_t second); /* 更新待显示数字 */
void Seg_ScanISR(void);                               /* TIM7 更新中断调用 */

#endif /* __SEG_H */
