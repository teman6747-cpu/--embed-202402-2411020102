/**
  ******************************************************************************
  * @file    app_display.c
  * @brief   LCD 布局：
  *            上半部白底：标题 y=24 / 时间 x=80,y=64(32 号, 红字绿底) / 日期星期 y=100
  *            下半部蓝底：温度 y=120 / 湿度 y=144 (24 号) / 状态 y=208 (16 号)
  *          时间每秒刷新一次，日期变化时先清整行再居中重画，避免旧字符残留。
  ******************************************************************************
  */
#include "main.h"
#include "lcd.h"
#include "app_display.h"
#include "app_time.h"
#include "dht11.h"
#include "seg.h"

#define ROW_DATE_Y0   100u
#define ROW_DATE_Y1   116u
#define TIME_X        80u
#define TIME_Y        64u
#define BOX_X0        76u
#define BOX_Y0        62u
#define BOX_X1        212u
#define BOX_Y1        98u

static const char *const k_weekname[7] = {
    "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"
};

static uint8_t s_last_version;
static uint8_t s_last_dht;
static uint8_t s_last_date_key;

static char *put2(char *p, uint8_t v)
{
    *p++ = (char)('0' + (v / 10u));
    *p++ = (char)('0' + (v % 10u));
    return p;
}

static char *putu(char *p, uint32_t v)
{
    char tmp[10];
    uint8_t n = 0;
    if (v == 0u) { *p++ = '0'; return p; }
    while (v > 0u) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (n > 0u) *p++ = tmp[--n];
    return p;
}

static char *puts_(char *p, const char *s)
{
    while (*s) *p++ = *s++;
    return p;
}

static void draw_time(const app_time_t *t)
{
    char buf[10];
    char *p = buf;

    p = put2(p, t->hour);   *p++ = ':';
    p = put2(p, t->minute); *p++ = ':';
    p = put2(p, t->second); *p = '\0';

    LCD_ShowString(TIME_X, TIME_Y, buf, 32, RED, GREEN);
}

static void draw_date(const app_time_t *t)
{
    char buf[24];
    char *p = buf;
    uint8_t wd = (uint8_t)((t->weekday >= 1u && t->weekday <= 7u) ? (t->weekday - 1u) : 0u);

    p = putu(p, t->year); *p++ = '-';
    p = put2(p, t->month); *p++ = '-';
    p = put2(p, t->day);   *p++ = ' ';
    p = puts_(p, k_weekname[wd]);
    *p = '\0';

    /* 整行清除后再居中绘制，星期名变短时不会留下旧字符 */
    LCD_Fill(0, ROW_DATE_Y0, LCD_W, ROW_DATE_Y1, WHITE);
    LCD_ShowStringCenter(ROW_DATE_Y0, buf, 16, BLUE, WHITE);
}

static void draw_sensor(const dht11_data_t *d)
{
    char buf[28];
    char *p;
    const char *st;

    /* 温度 */
    p = buf;
    p = puts_(p, "Temp: ");
    if (d->valid && d->temp_neg) *p++ = '-';
    p = putu(p, d->valid ? d->temp_int : 0u);
    *p++ = '.';
    *p++ = (char)('0' + (d->valid ? (d->temp_dec % 10u) : 0u));
    p = puts_(p, " C");
    *p = '\0';
    LCD_ShowString(16, 120, buf, 24, WHITE, BLUE);

    /* 湿度 */
    p = buf;
    p = puts_(p, "Humi: ");
    p = putu(p, d->valid ? d->humi_int : 0u);
    *p++ = '.';
    *p++ = (char)('0' + (d->valid ? (d->humi_dec % 10u) : 0u));
    p = puts_(p, " %RH");
    *p = '\0';
    LCD_ShowString(16, 144, buf, 24, WHITE, BLUE);

    /* 状态：正常时与课程参考界面一致只显示 "DHT11: OK"，
       异常时才追加成功/失败计数，便于现场核对 */
    p = buf;
    p = puts_(p, "DHT11: ");
    if (d->status == DHT11_OK)
    {
        p = puts_(p, "OK");
    }
    else
    {
        switch (d->status)
        {
        case DHT11_ERR_RANGE: st = "RANGE";   break;
        case DHT11_ERR_SUM:   st = "SUM ERR"; break;
        default:              st = "TIMEOUT"; break;
        }
        p = puts_(p, st);
        p = puts_(p, " (S:");
        p = putu(p, d->successes);
        p = puts_(p, " F:");
        p = putu(p, d->failures);
        *p++ = ')';
    }
    *p = '\0';

    LCD_Fill(0, 208, LCD_W, 224, BLUE);
    LCD_ShowString(16, 208, buf, 16, (d->status == DHT11_OK) ? WHITE : YELLOW, BLUE);
}

void Display_Init(void)
{
    app_time_t t;
    dht11_data_t d;

    LCD_Clear(WHITE);
    LCD_Fill(0, 120, LCD_W, LCD_H, BLUE);            /* 下半部蓝底，终点不含 */

    LCD_ShowStringCenter(24, "USART Clock + DHT11 Monitor", 16, BLUE, WHITE);
    LCD_Fill(BOX_X0, BOX_Y0, BOX_X1, BOX_Y1, GREEN); /* 时间的绿底 */

    AppTime_Snapshot(&t);
    __disable_irq();
    d = *(dht11_data_t *)&g_dht11;
    __enable_irq();

    draw_time(&t);
    draw_date(&t);
    draw_sensor(&d);
    Seg_SetTime(t.hour, t.minute, t.second);

    s_last_version  = t.version;
    s_last_dht      = g_dht11.updated;
    s_last_date_key = (uint8_t)((t.month << 3) ^ t.day ^ t.weekday ^ (t.year & 0xFFu));
}

void Display_Task(void)
{
    app_time_t t;
    dht11_data_t d;
    uint8_t date_key;

    AppTime_Snapshot(&t);
    __disable_irq();
    d = *(dht11_data_t *)&g_dht11;
    __enable_irq();

    if (t.version != s_last_version)
    {
        s_last_version = t.version;
        draw_time(&t);
        Seg_SetTime(t.hour, t.minute, t.second);

        date_key = (uint8_t)((t.month << 3) ^ t.day ^ t.weekday ^ (t.year & 0xFFu));
        if (date_key != s_last_date_key)
        {
            s_last_date_key = date_key;
            draw_date(&t);
        }
    }

    if (d.updated != s_last_dht)
    {
        s_last_dht = d.updated;
        draw_sensor(&d);
    }
}
