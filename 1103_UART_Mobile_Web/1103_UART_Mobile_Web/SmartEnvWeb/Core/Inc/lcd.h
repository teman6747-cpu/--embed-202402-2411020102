/**
  ******************************************************************************
  * @file    lcd.h
  * @brief   ILI9341 (320x240, FSMC NE4) 驱动接口
  *          横屏显示，坐标原点在左上角，x 向右、y 向下。
  ******************************************************************************
  */
#ifndef __LCD_H
#define __LCD_H

#include <stdint.h>

#define LCD_W 320
#define LCD_H 240

/* RGB565 常用色 */
#define WHITE   0xFFFF
#define BLACK   0x0000
#define BLUE    0x001F
#define RED     0xF800
#define GREEN   0x07E0
#define YELLOW  0xFFE0
#define GRAY    0x8410
#define DARKBLUE 0x0010

void LCD_Init(void);

/* 全屏填充 */
void LCD_Clear(uint16_t color);

/* 区域填充：填充 [x0,x1) x [y0,y1)，终点不包含在填充区内 */
void LCD_Fill(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t color);

void LCD_DrawPoint(uint16_t x, uint16_t y, uint16_t color);

/* size 支持 16 / 24 / 32，字符宽分别为 8 / 12 / 16 */
void LCD_ShowChar(uint16_t x, uint16_t y, char c, uint8_t size, uint16_t fc, uint16_t bc);
void LCD_ShowString(uint16_t x, uint16_t y, const char *s, uint8_t size, uint16_t fc, uint16_t bc);

/* 以 x=0..LCD_W 为范围居中显示一行 */
void LCD_ShowStringCenter(uint16_t y, const char *s, uint8_t size, uint16_t fc, uint16_t bc);

uint16_t LCD_StrWidth(const char *s, uint8_t size);

#endif /* __LCD_H */
