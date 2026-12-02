/**
  ******************************************************************************
  * @file    app_uart.h
  * @brief   USART1 接收队列、7 字节下行组包、0xFF 重同步探测、文本应答
  ******************************************************************************
  */
#ifndef __APP_UART_H
#define __APP_UART_H

#include <stdint.h>

/* 队列容量 128，保留一个空位区分空/满，最多缓存 127 字节 */
#define APP_UART_QUEUE_SIZE 128u

void AppUart_Init(void);              /* 清队列并启动第一次接收 */

void AppUart_RxByteISR(uint8_t byte); /* HAL_UART_RxCpltCallback 中调用 */
void AppUart_ErrorISR(void);          /* HAL_UART_ErrorCallback 中调用 */

void AppUart_Task(void);              /* 主循环：每次取出一个字节处理 */

uint32_t AppUart_Bytes(void);         /* 收到的字节总数 */
uint32_t AppUart_Frames(void);        /* 完整且合法的包数 */
uint32_t AppUart_Rejects(void);       /* 完整但被拒绝的包数 */
uint32_t AppUart_Errors(void);        /* 硬件错误次数 */
uint32_t AppUart_Overflows(void);     /* 队列溢出丢失字节数 */
uint32_t AppUart_Probes(void);        /* 收到 0xFF 重同步探测的次数 */
uint8_t  AppUart_AckCount(void);      /* 当前累计处理字节计数（0..255 回绕） */

#endif /* __APP_UART_H */
