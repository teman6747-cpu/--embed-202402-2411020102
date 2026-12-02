/**
  ******************************************************************************
  * @file    app_uart.c
  * @brief   串口接收：中断只入队，主循环组包、校验、写状态、回文本应答
  *
  *  下行协议（电脑 -> 开发板）：7 字节，依次为 年(后两位) 月 日 星期 时 分 秒
  *        年份范围 2000..2099，星期 1..7 对应周一..周日，无帧头。
  *  重同步：0xFF 对任何字段都非法，上位机发 0xFF 即要求开发板丢弃半包、
  *        重建组包边界，开发板回一条 ACK 文本确认。
  *  应答（开发板 -> 电脑）：ACK,<计数> / TIME,OK / TIME,INVALID，均为文本行。
  *        上一版固件是"每收一字节回一个二进制计数"，本实验必须改成文本：
  *        上行同时存在 ENV 文本流，二进制应答会被上位机当成文本字符，
  *        造成行解析错乱与半包，因此应答只在"探测/整包判定"时发一次。
  ******************************************************************************
  */
#include "main.h"
#include "app_uart.h"
#include "app_time.h"
#include "app_report.h"

extern UART_HandleTypeDef huart1;

#define PACK_LEN 7u

static volatile uint8_t  s_q[APP_UART_QUEUE_SIZE];
static volatile uint16_t s_head;          /* 中断写位置 */
static volatile uint16_t s_tail;          /* 主循环读位置 */

static volatile uint32_t s_bytes;
static volatile uint32_t s_frames;
static volatile uint32_t s_rejects;
static volatile uint32_t s_errors;
static volatile uint32_t s_overflows;
static volatile uint32_t s_probes;
static volatile uint8_t  s_ack;

static uint8_t s_pack[PACK_LEN];
static uint8_t s_pos;

static uint8_t s_rx_tmp;                  /* HAL 单字节接收缓冲 */

static uint8_t days_in_month(uint8_t month, uint16_t year)
{
    static const uint8_t dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (month < 1u || month > 12u) return 0;
    if (month == 2u && ((year % 4u == 0u && year % 100u != 0u) || (year % 400u == 0u))) return 29;
    return dim[month - 1u];
}

/* 完整包合法性：非法日期、越界时分秒、星期不在 1..7 都不写入状态 */
static uint8_t pack_is_valid(const uint8_t *p)
{
    uint16_t year = (uint16_t)(2000u + p[0]);

    if (p[0] > 99u)              return 0u;
    if (p[1] < 1u || p[1] > 12u) return 0u;
    if (p[2] < 1u)               return 0u;
    if (p[2] > days_in_month(p[1], year)) return 0u;
    if (p[3] < 1u || p[3] > 7u)  return 0u;   /* 先查范围再索引星期数组 */
    if (p[4] > 23u)              return 0u;
    if (p[5] > 59u)              return 0u;
    if (p[6] > 59u)              return 0u;
    return 1u;
}

static uint8_t queue_pop(uint8_t *out)
{
    if (s_tail == s_head) return 0u;
    *out  = s_q[s_tail];
    s_tail = (uint16_t)((s_tail + 1u) % APP_UART_QUEUE_SIZE);
    return 1u;
}

void AppUart_Init(void)
{
    s_head = s_tail = 0u;
    s_pos  = 0u;
    s_ack  = 0u;
    s_bytes = s_frames = s_rejects = s_errors = s_overflows = s_probes = 0u;

    __HAL_UART_CLEAR_OREFLAG(&huart1);
    (void)HAL_UART_Receive_IT(&huart1, &s_rx_tmp, 1);
}

void AppUart_RxByteISR(uint8_t byte)
{
    uint16_t next = (uint16_t)((s_head + 1u) % APP_UART_QUEUE_SIZE);

    s_bytes++;
    if (next == s_tail)
    {
        s_overflows++;                 /* 队列满，明确记一次溢出，不静默丢字节 */
    }
    else
    {
        s_q[s_head] = byte;
        s_head = next;
    }

    /* 回调完成一次接收后必须重新挂接收，否则只会收到首字节 */
    (void)HAL_UART_Receive_IT(&huart1, &s_rx_tmp, 1);
}

void AppUart_ErrorISR(void)
{
    s_errors++;
    __HAL_UART_CLEAR_OREFLAG(&huart1);
    (void)HAL_UART_Receive_IT(&huart1, &s_rx_tmp, 1);
}

void AppUart_Task(void)
{
    uint8_t b;

    if (!queue_pop(&b)) return;        /* 每次主循环处理一个字节 */

    /* 累计处理字节计数，0..255 回绕；语义与上一版固件一致，只是改成文本输出 */
    s_ack++;

    if (b == 0xFFu)
    {
        /* 0xFF 对 7 个字段中的任何一个都非法，因此只可能来自上位机的重同步探测：
           丢弃当前半包，重新对齐组包边界，并回一条文本 ACK 让主机确认 */
        s_pos = 0u;
        s_probes++;
        AppReport_Ack(s_ack);
        return;
    }

    s_pack[s_pos++] = b;

    if (s_pos >= PACK_LEN)
    {
        s_pos = 0u;
        if (pack_is_valid(s_pack))
        {
            AppTime_SetDateTime((uint16_t)(2000u + s_pack[0]), s_pack[1], s_pack[2],
                                s_pack[3], s_pack[4], s_pack[5], s_pack[6]);
            s_frames++;
            AppReport_TimeResult(1u);           /* 校时成功 -> TIME,OK */
        }
        else
        {
            s_rejects++;               /* 整组拒绝，原日期时间继续走 */
            AppReport_TimeResult(0u);  /* 校时失败 -> TIME,INVALID */
        }
    }
}

uint32_t AppUart_Bytes(void)     { return s_bytes; }
uint32_t AppUart_Frames(void)    { return s_frames; }
uint32_t AppUart_Rejects(void)   { return s_rejects; }
uint32_t AppUart_Errors(void)    { return s_errors; }
uint32_t AppUart_Overflows(void) { return s_overflows; }
uint32_t AppUart_Probes(void)    { return s_probes; }
uint8_t  AppUart_AckCount(void)  { return s_ack; }

/* -------------------------------------------------------------------------- */
/* HAL 回调：只做入队与续订，不在中断里组包或写 LCD                            */
/* -------------------------------------------------------------------------- */
void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1)
    {
        AppUart_RxByteISR(s_rx_tmp);
    }
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1)
    {
        AppUart_ErrorISR();
    }
}
