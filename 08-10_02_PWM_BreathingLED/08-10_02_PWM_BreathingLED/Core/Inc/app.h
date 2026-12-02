/**
  ******************************************************************************
  * @file    app.h
  * @brief   实验三  PWM 调光与按键控制呼吸灯 —— 应用层接口
  * @note    在上一实验（EXTI + TIM 按键控制 LED 闪烁，08-10_01_EXTI_TIM_Blink）基础上完成：
  *          保留 EXTI0 候选事件 + TIM6 1 ms 节拍 + 主循环消抖的结构，
  *          把 PF6 由普通 GPIO 输出改为 TIM10_CH1 复用输出（AF3），
  *          模式由 2 种扩展为 3 种（常亮 / 闪烁 / 呼吸）。
  *          硬件：STM32F407ZET6 / L7-PF6(TIM10_CH1，低电平点亮) / K1-PE0(上拉)
  ******************************************************************************
  */

#ifndef __APP_H
#define __APP_H

#ifdef __cplusplus
extern "C" {
#endif

#include "main.h"

/* ============================ PWM 参数 ====================================
 * TIM10_CH1：输入时钟 168 MHz（APB2 定时器时钟），PSC=20，ARR=799
 *   f_PWM = 168 MHz / (20+1) / (799+1) = 10 kHz      T_PWM = 100 us
 * CCR1 取 0..800（0..ARR+1）。OC1 为低极性、PF6 低电平点亮，所以
 *   有效(点亮)占空比 = CCR1 / 800
 *   CCR1=0 -> 熄灭，200 -> 25%，400 -> 50%，800 -> 100% 持续点亮
 * ========================================================================= */
#define APP_PWM_MAX            800u   /* CCR1 上限，对应点亮占空比 100% */
#define APP_PWM_STEP           4u     /* 呼吸时每次改变的 CCR1 步长 */

/* ======================== 呼吸速度（任务4） ==============================
 * CCR1 从 0 走到 800 需要 800/APP_PWM_STEP = 200 步
 *   更新间隔 5 ms  -> 200*5  = 1000 ms 变亮，再 1000 ms 变暗，完整周期 2 s
 *   更新间隔 10 ms -> 200*10 = 2000 ms 变亮，再 2000 ms 变暗，完整周期 4 s
 * 只改这两个宏之一，TIM6 的 1 ms 节拍和 TIM10 的 10 kHz PWM 都不动。
 * ======================================================================= */
#define APP_BREATH_STEP_MS_2S  5u
#define APP_BREATH_STEP_MS_4S  10u

/* 基础版本用 _2S；换成 APP_BREATH_STEP_MS_4S 即为 4 s 验证版本 */
#ifndef APP_BREATH_STEP_MS
#define APP_BREATH_STEP_MS     APP_BREATH_STEP_MS_2S
#endif

/* ======================= 固定占空比测试（任务1） =========================
 * 置 1 后停用三种灯效与按键切换，只把 CCR1 固定在 APP_FIXED_DUTY_VALUE，
 * 依次改成 0 / 200 / 400 / 800 观察亮度，测试完改回 0。
 * ======================================================================= */
#ifndef APP_FIXED_DUTY_TEST
#define APP_FIXED_DUTY_TEST    0
#endif
#define APP_FIXED_DUTY_VALUE   400u

#define APP_BLINK_HALF_MS      500u   /* 闪烁翻转间隔，完整周期约 1 s */
#define APP_KEY_DEBOUNCE_MS    20u    /* 按键消抖采样时间 */

/* 三种灯效模式，编号与实验要求一致，按 0->1->2->0 循环 */
typedef enum {
  APP_MODE_ALWAYS_ON = 0,             /* 常亮：CCR1 = 800 */
  APP_MODE_BLINK     = 1,             /* 闪烁：每 500 ms 在 0/800 间切换 */
  APP_MODE_BREATH    = 2              /* 呼吸：每 5 ms 改变 CCR1 4 个计数 */
} App_Mode_t;

void       App_Init(void);            /* 启动 TIM6 节拍、TIM10 PWM，进入默认常亮 */
void       App_Poll(void);            /* 主循环：取事件、消抖、切模式、更新 CCR1 */
void       App_OnMsTick(void);        /* TIM6 更新中断回调（1 ms） */
void       App_OnKeyEdge(void);       /* PE0 下降沿中断回调 */
uint32_t   App_GetMs(void);
App_Mode_t App_GetMode(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_H */
