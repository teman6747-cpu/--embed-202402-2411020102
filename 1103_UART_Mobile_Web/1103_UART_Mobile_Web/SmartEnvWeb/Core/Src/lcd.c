/**
  ******************************************************************************
  * @file    lcd.c
  * @brief   ILI9341 驱动，FSMC NE4：
  *          命令口 0x6C000000（A6=0），数据口 0x6C000080（A6=1）
  *          字模来自 lcdfont.h，行优先、每行一个 16 位掩码、bit15 为最左列。
  ******************************************************************************
  */
#include "main.h"
#include "lcd.h"
#include "lcdfont.h"

#define LCD_CMD_ADDR   0x6C000000u
#define LCD_DATA_ADDR  0x6C000080u

#define LCD_CMD(c)   (*(volatile uint16_t *)LCD_CMD_ADDR  = (uint16_t)(c))
#define LCD_DAT(d)   (*(volatile uint16_t *)LCD_DATA_ADDR = (uint16_t)(d))

static void LCD_SetWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    LCD_CMD(0x2A);
    LCD_DAT(x0 >> 8); LCD_DAT(x0 & 0xFF);
    LCD_DAT(x1 >> 8); LCD_DAT(x1 & 0xFF);
    LCD_CMD(0x2B);
    LCD_DAT(y0 >> 8); LCD_DAT(y0 & 0xFF);
    LCD_DAT(y1 >> 8); LCD_DAT(y1 & 0xFF);
    LCD_CMD(0x2C);
}

/* 面板初始化序列，与第 11 章驱动保持一致（0x36=0x68 为横屏、BGR） */
static void LCD_PanelInit(void)
{
    LCD_CMD(0xCF); LCD_DAT(0x00); LCD_DAT(0xC1); LCD_DAT(0x30);
    LCD_CMD(0xED); LCD_DAT(0x64); LCD_DAT(0x03); LCD_DAT(0x12); LCD_DAT(0x81);
    LCD_CMD(0xE8); LCD_DAT(0x85); LCD_DAT(0x10); LCD_DAT(0x7A);
    LCD_CMD(0xCB); LCD_DAT(0x39); LCD_DAT(0x2C); LCD_DAT(0x00); LCD_DAT(0x34); LCD_DAT(0x02);
    LCD_CMD(0xF7); LCD_DAT(0x20);
    LCD_CMD(0xEA); LCD_DAT(0x00); LCD_DAT(0x00);
    LCD_CMD(0xC0); LCD_DAT(0x1B);
    LCD_CMD(0xC1); LCD_DAT(0x01);
    LCD_CMD(0xC5); LCD_DAT(0x30); LCD_DAT(0x30);
    LCD_CMD(0xC7); LCD_DAT(0xB7);
    LCD_CMD(0x36); LCD_DAT(0x68);
    LCD_CMD(0x3A); LCD_DAT(0x55);
    LCD_CMD(0xB1); LCD_DAT(0x00); LCD_DAT(0x1A);
    LCD_CMD(0xB6); LCD_DAT(0x0A); LCD_DAT(0xA2);
    LCD_CMD(0xF2); LCD_DAT(0x00);
    LCD_CMD(0x26); LCD_DAT(0x01);
    LCD_CMD(0xE0); LCD_DAT(0x0F); LCD_DAT(0x2A); LCD_DAT(0x28); LCD_DAT(0x08); LCD_DAT(0x0E);
    LCD_DAT(0x08); LCD_DAT(0x54); LCD_DAT(0xA9); LCD_DAT(0x43); LCD_DAT(0x0A); LCD_DAT(0x0F);
    LCD_DAT(0x00); LCD_DAT(0x00); LCD_DAT(0x00); LCD_DAT(0x00);
    LCD_CMD(0xE1); LCD_DAT(0x00); LCD_DAT(0x15); LCD_DAT(0x17); LCD_DAT(0x07); LCD_DAT(0x11);
    LCD_DAT(0x06); LCD_DAT(0x2B); LCD_DAT(0x56); LCD_DAT(0x3C); LCD_DAT(0x05); LCD_DAT(0x10);
    LCD_DAT(0x0F); LCD_DAT(0x3F); LCD_DAT(0x3F); LCD_DAT(0x0F);

    LCD_CMD(0x11);          /* Sleep out */
}

void LCD_Init(void)
{
    HAL_Delay(5);
    LCD_CMD(0x01);          /* 软复位 */
    HAL_Delay(120);
    LCD_PanelInit();
    HAL_Delay(120);         /* 等待 Sleep out 稳定 */
    LCD_CMD(0x29);          /* Display on */
    LCD_Clear(WHITE);
}

void LCD_Clear(uint16_t color)
{
    LCD_Fill(0, 0, LCD_W, LCD_H, color);
}

void LCD_Fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color)
{
    uint32_t n;

    if (x0 >= x1 || y0 >= y1) return;
    if (x1 > LCD_W) x1 = LCD_W;
    if (y1 > LCD_H) y1 = LCD_H;

    LCD_SetWindow(x0, y0, x1 - 1, y1 - 1);
    n = (uint32_t)(x1 - x0) * (uint32_t)(y1 - y0);
    while (n--) LCD_DAT(color);
}

void LCD_DrawPoint(uint16_t x, uint16_t y, uint16_t color)
{
    if (x >= LCD_W || y >= LCD_H) return;
    LCD_SetWindow(x, y, x, y);
    LCD_DAT(color);
}

uint16_t LCD_StrWidth(const char *s, uint8_t size)
{
    uint8_t w = (size == 16) ? 8 : ((size == 24) ? 12 : 16);
    uint16_t n = 0;
    while (s && *s++) n++;
    return (uint16_t)(n * w);
}

void LCD_ShowChar(uint16_t x, uint16_t y, char c, uint8_t size, uint16_t fc, uint16_t bc)
{
    uint8_t w, r, col;
    const uint16_t *rows;

    if (c < 32 || c > 126) c = ' ';
    if (size == 16)      { w = 8;  rows = lcd_font16[c - 32]; }
    else if (size == 24) { w = 12; rows = lcd_font24[c - 32]; }
    else                 { size = 32; w = 16; rows = lcd_font32[c - 32]; }

    if (x + w > LCD_W || y + size > LCD_H) return;

    LCD_SetWindow(x, y, x + w - 1, y + size - 1);
    for (r = 0; r < size; r++)
    {
        uint16_t mask = rows[r];
        for (col = 0; col < w; col++)
        {
            LCD_DAT(((mask >> (15 - col)) & 0x01u) ? fc : bc);
        }
    }
}

void LCD_ShowString(uint16_t x, uint16_t y, const char *s, uint8_t size, uint16_t fc, uint16_t bc)
{
    uint8_t w = (size == 16) ? 8 : ((size == 24) ? 12 : 16);

    while (s && *s)
    {
        if (x + w > LCD_W) break;
        LCD_ShowChar(x, y, *s, size, fc, bc);
        x += w;
        s++;
    }
}

void LCD_ShowStringCenter(uint16_t y, const char *s, uint8_t size, uint16_t fc, uint16_t bc)
{
    uint16_t w = LCD_StrWidth(s, size);
    uint16_t x = (w < LCD_W) ? (uint16_t)((LCD_W - w) / 2) : 0;
    LCD_ShowString(x, y, s, size, fc, bc);
}
