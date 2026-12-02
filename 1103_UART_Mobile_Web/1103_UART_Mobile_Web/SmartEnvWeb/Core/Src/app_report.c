/**
  ******************************************************************************
  * @file    app_report.c
  * @brief   USART1 文本上报实现：环形缓冲 + 单字节中断发送
  *
  *  上行消息格式（ASCII，逗号分隔，"\r\n" 结尾）
  *    ENV,<序号>,<温度x10>,<湿度x10>,<状态码>,<hh:mm:ss>   例 ENV,1490,208,630,0,13:02:22
  *    ERR,<状态码>,<连续失败次数>                        例 ERR,1,3
  *    ACK,<累计处理字节计数 0..255>                      例 ACK,17
  *    TIME,OK / TIME,INVALID
  *
  *  温度放大 10 倍用有符号整数表示，避免在 MCU 上引入浮点格式化。
  ******************************************************************************
  */
#include "main.h"
#include "app_report.h"
#include "app_time.h"
#include "dht11.h"

extern UART_HandleTypeDef huart1;

/* ---------------- 发送环形缓冲 ---------------- */
static volatile uint8_t  s_buf[APP_REPORT_BUF_SIZE];
static volatile uint16_t s_head;          /* 写入位置 */
static volatile uint16_t s_tail;          /* 读出位置 */
static volatile uint8_t  s_busy;          /* 1 = 有一字节正在中断发送 */
static uint8_t           s_txbyte;        /* 中断发送的单字节缓冲 */

static volatile uint32_t s_sent;
static volatile uint32_t s_dropped;
static uint32_t          s_samples;
static uint16_t          s_seq;

static uint8_t  s_last_updated;           /* 上次看到的 dht11.updated */
static uint8_t  s_fail_run;               /* 连续失败次数 */

/* ---------------- 无 printf 的数字格式化 ---------------- */
static void put_char(char c)
{
    uint16_t next = (uint16_t)((s_head + 1u) % APP_REPORT_BUF_SIZE);

    if (next == s_tail)
    {
        /* 缓冲满：丢弃最旧的一个字节，保证新数据（尤其是 ENV）优先 */
        s_tail = (uint16_t)((s_tail + 1u) % APP_REPORT_BUF_SIZE);
        s_dropped++;
    }
    s_buf[s_head] = (uint8_t)c;
    s_head = next;
}

static void put_str(const char *s)
{
    while (*s != '\0')
    {
        put_char(*s++);
    }
}

static void put_u16(uint16_t v)
{
    char tmp[5];
    uint8_t n = 0u;

    if (v == 0u)
    {
        put_char('0');
        return;
    }
    while (v > 0u && n < 5u)
    {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u)
    {
        put_char(tmp[--n]);
    }
}

static void put_i16(int16_t v)
{
    if (v < 0)
    {
        put_char('-');
        put_u16((uint16_t)(-v));
    }
    else
    {
        put_u16((uint16_t)v);
    }
}

static void put_2d(uint8_t v)
{
    put_char((char)('0' + (v / 10u) % 10u));
    put_char((char)('0' + (v % 10u)));
}

/* ---------------- 对外接口 ---------------- */
void AppReport_Init(void)
{
    s_head = s_tail = 0u;
    s_busy = 0u;
    s_sent = s_dropped = 0u;
    s_samples = 0u;
    s_seq = 0u;
    s_last_updated = g_dht11.updated;
    s_fail_run = 0u;
}

void AppReport_TxByteISR(void)
{
    s_busy = 0u;                          /* 发送完成，把机会让给 AppReport_Task */
}

void AppReport_Task(void)
{
    uint8_t updated = g_dht11.updated;

    /* 1) DHT11 每次更新（成功或失败）产生一条上报，绝不阻塞 */
    if (updated != s_last_updated)
    {
        app_time_t t;
        int16_t  t_x10;
        uint16_t h_x10;

        s_last_updated = updated;
        s_seq++;
        AppTime_Snapshot(&t);

        if (g_dht11.status == DHT11_OK)
        {
            s_fail_run = 0u;
            s_samples++;
            t_x10 = (int16_t)g_dht11.temp_int * 10;
            if (g_dht11.temp_neg) t_x10 = (int16_t)(-t_x10);
            t_x10 = (int16_t)(t_x10 + (int16_t)g_dht11.temp_dec);
            h_x10 = (uint16_t)g_dht11.humi_int * 10u + (uint16_t)g_dht11.humi_dec;

            AppReport_Env(s_seq, t_x10, h_x10, g_dht11.status, t.hour, t.minute, t.second);
        }
        else
        {
            if (s_fail_run < 255u) s_fail_run++;
            AppReport_Err(g_dht11.status, (uint16_t)(s_fail_run + 1u));
        }
    }

    /* 2) 推进中断发送：缓冲有数据且上一字节已发完 */
    if (!s_busy && s_head != s_tail && huart1.gState == HAL_UART_STATE_READY)
    {
        s_txbyte = s_buf[s_tail];
        s_tail = (uint16_t)((s_tail + 1u) % APP_REPORT_BUF_SIZE);
        s_busy = 1u;
        if (HAL_UART_Transmit_IT(&huart1, &s_txbyte, 1u) != HAL_OK)
        {
            s_busy = 0u;                  /* 启动失败：下一轮重试，不丢数据 */
            s_tail = (uint16_t)((s_tail + APP_REPORT_BUF_SIZE - 1u) % APP_REPORT_BUF_SIZE);
        }
        else
        {
            s_sent++;
        }
    }
}

void AppReport_Env(uint16_t seq, int16_t temp_x10, uint16_t humi_x10,
                   uint8_t status, uint8_t hh, uint8_t mm, uint8_t ss)
{
    put_str("ENV,");
    put_u16(seq);
    put_char(',');
    put_i16(temp_x10);
    put_char(',');
    put_u16(humi_x10);
    put_char(',');
    put_u16(status);
    put_char(',');
    put_2d(hh); put_char(':');
    put_2d(mm); put_char(':');
    put_2d(ss);
    put_str("\r\n");
}

void AppReport_Err(uint8_t status, uint16_t fails)
{
    put_str("ERR,");
    put_u16(status);
    put_char(',');
    put_u16(fails);
    put_str("\r\n");
}

void AppReport_Ack(uint8_t count)
{
    put_str("ACK,");
    put_u16(count);
    put_str("\r\n");
}

void AppReport_TimeResult(uint8_t ok)
{
    put_str(ok ? "TIME,OK\r\n" : "TIME,INVALID\r\n");
}

uint32_t AppReport_Sent(void)    { return s_sent; }
uint32_t AppReport_Dropped(void) { return s_dropped; }
uint32_t AppReport_Samples(void) { return s_samples; }
uint8_t  AppReport_Busy(void)    { return s_busy; }

/* -------------------------------------------------------------------------- */
/* HAL 回调：一字节发完只清忙标志，下一字节由主循环的 AppReport_Task 续上      */
/* -------------------------------------------------------------------------- */
void HAL_UART_TxCpltCallback(UART_HandleTypeDef *huart)
{
    if (huart->Instance == USART1)
    {
        AppReport_TxByteISR();
    }
}
