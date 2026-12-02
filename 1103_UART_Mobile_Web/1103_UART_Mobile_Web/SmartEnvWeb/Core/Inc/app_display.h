/**
  ******************************************************************************
  * @file    app_display.h
  * @brief   LCD 布局与局部刷新
  ******************************************************************************
  */
#ifndef __APP_DISPLAY_H
#define __APP_DISPLAY_H

#include <stdint.h>

void Display_Init(void);   /* 画背景与固定文本（标题、图标区） */
void Display_Task(void);   /* 主循环：只重画发生变化的部分 */

#endif /* __APP_DISPLAY_H */
