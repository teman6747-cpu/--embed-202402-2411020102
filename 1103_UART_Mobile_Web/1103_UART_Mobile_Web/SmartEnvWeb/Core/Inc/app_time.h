/**
  ******************************************************************************
  * @file    app_time.h
  * @brief   软件时钟（TIM6 1Hz）与 PE0/PE1/PE2 调时接口
  ******************************************************************************
  */
#ifndef __APP_TIME_H
#define __APP_TIME_H

#include <stdint.h>

typedef struct
{
    uint16_t year;      /* 完整年份，例如 2026，范围 2000..2099 */
    uint8_t  month;     /* 1..12  */
    uint8_t  day;       /* 1..31  */
    uint8_t  weekday;   /* 1..7，1=周一 */
    uint8_t  hour;      /* 0..23  */
    uint8_t  minute;    /* 0..59  */
    uint8_t  second;    /* 0..59  */
    uint8_t  version;   /* 每次变化自增，显示层据此判断是否需要重画 */
} app_time_t;

void AppTime_Init(void);                 /* 设定复位后的初始日期时间 */

void AppTime_Tick1Hz(void);              /* TIM6 更新中断调用：秒递增 */

/* 完整 7 字段一次性写入（内部短暂屏蔽 TIM6 中断） */
void AppTime_SetDateTime(uint16_t year, uint8_t month, uint8_t day, uint8_t weekday,
                         uint8_t hour, uint8_t minute, uint8_t second);

void AppTime_Snapshot(app_time_t *out);  /* 关中断拷贝一份一致的时间 */

void AppTime_Task(void);                 /* 主循环：按键消抖 + 调时 */

void AppKey_EdgeISR(uint16_t pin);       /* EXTI0/1/2 中断调用，只记录时刻 */

#endif /* __APP_TIME_H */
