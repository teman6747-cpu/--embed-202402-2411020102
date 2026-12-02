/**
  ******************************************************************************
  * @file    dht11.h
  * @brief   板载 DHT11（PC13）非阻塞驱动接口
  *          单总线时序由双边沿 EXTI + DWT 周期计数完成，主循环只推进状态机。
  ******************************************************************************
  */
#ifndef __DHT11_H
#define __DHT11_H

#include <stdint.h>

/* status 取值 */
#define DHT11_OK          0u   /* 本次读取成功 */
#define DHT11_ERR_TIMEOUT 1u   /* 超时或脉冲数不足 */
#define DHT11_ERR_RANGE   2u   /* 高电平宽度越界（不是 0/1） */
#define DHT11_ERR_SUM     3u   /* 40 位求和校验失败 */

typedef struct
{
    uint8_t  humi_int;     /* 湿度整数部分 %RH */
    uint8_t  humi_dec;     /* 湿度小数部分 */
    uint8_t  temp_int;     /* 温度整数部分 C */
    uint8_t  temp_dec;     /* 温度小数部分 */
    uint8_t  temp_neg;     /* 1 表示零下 */

    uint8_t  raw[5];       /* 原始 5 字节 */
    uint8_t  status;       /* 最近一次读取结果，见 DHT11_ERR_* */
    uint8_t  valid;        /* 至少成功过一次，失败时旧数据仍然可用 */
    uint16_t successes;
    uint16_t failures;
    uint8_t  updated;      /* 每次状态或数据变化自增，供显示层判断是否需要重画 */
} dht11_data_t;

extern volatile dht11_data_t g_dht11;

void DHT11_Init(void);        /* 打开 DWT、配置 PC13，进入上电等待 */
void DHT11_Task(void);        /* 主循环调用，推进采集状态机 */
void DHT11_EXTI_Handler(void);/* EXTI15_10 中断中调用，只做脉宽记录 */

#endif /* __DHT11_H */
