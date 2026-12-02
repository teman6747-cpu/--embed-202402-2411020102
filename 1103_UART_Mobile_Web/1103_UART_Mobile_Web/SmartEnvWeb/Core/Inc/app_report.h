/**
  ******************************************************************************
  * @file    app_report.h
  * @brief   USART1 文本上报：ENV / ERR / ACK / TIME 四类消息
  *
  *  设计要点（对应课程实验要求）
  *  1) 上行一律为 ASCII 文本行，以 "\r\n" 结束，上位机按行解析；
  *     这样 ENV 数据与 ACK/TIME 应答不会互相污染，也不会出现
  *     二进制字节被误当成文本字符的半包问题。
  *  2) 发送走 512 字节环形缓冲 + 单字节中断发送，主循环只做"取一个字节启动发送"，
  *     从不阻塞等待 TXE，所以电脑拔线、上位机卡死都不会拖住 LCD / 走时 / 采集。
  *  3) 缓冲满时丢弃最旧的数据并且计数（AppReport_Dropped），不静默丢。
  ******************************************************************************
  */
#ifndef __APP_REPORT_H
#define __APP_REPORT_H

#include <stdint.h>

#define APP_REPORT_BUF_SIZE 512u

void AppReport_Init(void);        /* 清空发送缓冲与统计 */
void AppReport_Task(void);        /* 主循环调用：轮询 DHT11 变化 + 推进发送 */
void AppReport_TxByteISR(void);   /* HAL_UART_TxCpltCallback 中调用 */

/* 四类上行消息 */
void AppReport_Env(uint16_t seq, int16_t temp_x10, uint16_t humi_x10,
                   uint8_t status, uint8_t hh, uint8_t mm, uint8_t ss);
void AppReport_Err(uint8_t status, uint16_t fails);
void AppReport_Ack(uint8_t count);
void AppReport_TimeResult(uint8_t ok);

/* 统计 */
uint32_t AppReport_Sent(void);       /* 已成功交给中断发送的字节数 */
uint32_t AppReport_Dropped(void);    /* 因缓冲满被丢弃的字节数 */
uint32_t AppReport_Samples(void);    /* 已上报的采样条数 */
uint8_t  AppReport_Busy(void);       /* 1 = 正在发送 */

#endif /* __APP_REPORT_H */
