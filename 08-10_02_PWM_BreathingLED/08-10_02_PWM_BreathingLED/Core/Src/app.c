/**
  ******************************************************************************
  * @file    app.c
  * @brief   实验三  PWM 调光与按键控制呼吸灯 —— 应用层实现
  *
  *  在上一实验的结构上扩展（分工与实验要求第六节对应）：
  *    EXTI0 用户回调  ：只记录 PE0 的候选边沿
  *    TIM6 周期回调   ：应用时间计数 app_ms++
  *    主循环          ：取走事件、消抖、切换模式、按时间条件更新 CCR1
  *    TIM10 硬件      ：按 PSC/ARR/CCR1 自动比较输出 PWM，CPU 不参与波形产生
  ******************************************************************************
  */

#include "app.h"

/* htim6 / htim10 在 main.c 中定义（CubeMX 生成），这里只做外部声明 */
extern TIM_HandleTypeDef htim6;
extern TIM_HandleTypeDef htim10;

/* ==================== 中断与主循环共享的变量 ==================== */
static volatile uint32_t s_ms;          /* 1 ms 应用节拍，只由 TIM6 中断递增 */
static volatile uint8_t  s_key_event;   /* 1 = 捕获到按键候选边沿，由主循环取走 */

/* ==================== 只由主循环访问的变量 ==================== */
static App_Mode_t s_mode;               /* 当前灯效模式 */
static uint32_t   s_effect_base;        /* 灯效计时基准 */
static uint16_t   s_level;              /* 当前写入 CCR1 的比较值 */
static int8_t     s_dir;                /* 呼吸方向：+1 变亮，-1 变暗 */
static uint8_t    s_blink_on;           /* 闪烁当前是否点亮 */
static uint32_t   s_poll_ms;            /* 上次采样所处的毫秒数 */

static uint8_t    s_key_armed;          /* 已收到候选事件，正在 20 ms 采样窗口内 */
static uint8_t    s_key_holding;        /* 已确认按下，等待 20 ms 高电平确认释放 */
static uint16_t   s_key_cnt;            /* 连续同电平采样计数 */

/* --------------------------------------------------------------------------
 * 内部函数
 * ------------------------------------------------------------------------ */

/* 写 CCR1。
 * TIM10 配成 PWM Mode 1 + OC1 低极性：CNT < CCR1 期间输出低电平，
 * L7 低电平点亮，因此 有效(点亮)占空比 = CCR1 / (ARR+1) = CCR1 / 800。 */
static void pwm_set(uint16_t ccr)
{
  __HAL_TIM_SET_COMPARE(&htim10, TIM_CHANNEL_1, ccr);
  s_level = ccr;
}

/* 进入某个灯效：重置亮度、方向和计时基准，保证切换后现象稳定可重复 */
static void effect_enter(App_Mode_t mode)
{
  s_mode        = mode;
  s_effect_base = s_ms;      /* 以切换时刻为新基准，不沿用上一模式的相位 */
  s_dir         = 1;

  switch (mode)
  {
    case APP_MODE_ALWAYS_ON:
      pwm_set(APP_PWM_MAX);  /* CCR1=800 -> 占空比 100% -> 持续点亮 */
      break;

    case APP_MODE_BLINK:
      s_blink_on = 1;
      pwm_set(APP_PWM_MAX);  /* 先点亮，500 ms 后熄灭 */
      break;

    case APP_MODE_BREATH:
    default:
      pwm_set(0);            /* 从最暗开始，先变亮 */
      break;
  }
}

/* 模式循环：常亮 -> 闪烁 -> 呼吸 -> 常亮 */
static void effect_next(void)
{
  effect_enter((App_Mode_t)(((uint8_t)s_mode + 1u) % 3u));
}

/* 取走候选事件并清零：读 + 清零是两步操作，用很短临界区保护，避免丢事件 */
static uint8_t key_take_event(void)
{
  uint8_t  evt;
  uint32_t primask = __get_PRIMASK();

  __disable_irq();
  evt         = s_key_event;
  s_key_event = 0;
  if (primask == 0u)
  {
    __enable_irq();
  }
  return evt;
}

/* 按键采样状态机：每 1 ms 调用一次，完全非阻塞 */
static void key_sample_1ms(void)
{
  GPIO_PinState level = HAL_GPIO_ReadPin(K1_GPIO_Port, K1_Pin);

  if (s_key_holding != 0u)
  {
    /* 已确认按下：连续 20 次高电平采样才认为释放 */
    if (level == GPIO_PIN_SET)
    {
      if (++s_key_cnt >= APP_KEY_DEBOUNCE_MS)
      {
        s_key_holding = 0u;
        s_key_cnt     = 0u;
      }
    }
    else
    {
      s_key_cnt = 0u;
    }
    return;
  }

  if (s_key_armed == 0u)
  {
    return;                   /* 没有候选事件就不采样 */
  }

  /* 候选事件之后：连续 20 次低电平采样才确认一次按下 */
  if (level == GPIO_PIN_RESET)
  {
    if (++s_key_cnt >= APP_KEY_DEBOUNCE_MS)
    {
      s_key_cnt     = 0u;
      s_key_armed   = 0u;
      s_key_holding = 1u;     /* 锁定本次按下，按住不放不重复切换 */
#if (APP_FIXED_DUTY_TEST)
      /* 任务1固定占空比测试期间不切换模式，避免 CCR1 被灯效覆盖 */
#else
      effect_next();
#endif
    }
  }
  else
  {
    s_key_armed = 0u;         /* 抖动回到高电平，本次候选作废 */
    s_key_cnt   = 0u;
  }
}

/* 按当前模式和时间条件更新 CCR1，不使用阻塞延时 */
static void effect_update(uint32_t now)
{
#if (APP_FIXED_DUTY_TEST)
  (void)now;                  /* 固定占空比测试时不更新，避免覆盖测试值 */
#else
  switch (s_mode)
  {
    case APP_MODE_ALWAYS_ON:
      /* CCR1 保持 800，无需动作 */
      break;

    case APP_MODE_BLINK:
      if ((now - s_effect_base) >= APP_BLINK_HALF_MS)
      {
        s_effect_base += APP_BLINK_HALF_MS;   /* 累加基准，长时间运行不漂移 */
        s_blink_on = (uint8_t)(s_blink_on == 0u);
        pwm_set(s_blink_on ? APP_PWM_MAX : 0u);
      }
      break;

    case APP_MODE_BREATH:
    default:
      if ((now - s_effect_base) >= APP_BREATH_STEP_MS)
      {
        int32_t lvl;

        s_effect_base += APP_BREATH_STEP_MS;
        lvl = (int32_t)s_level + (int32_t)s_dir * (int32_t)APP_PWM_STEP;

        if (lvl >= (int32_t)APP_PWM_MAX)
        {
          lvl   = (int32_t)APP_PWM_MAX;       /* 到最亮后转折变暗 */
          s_dir = -1;
        }
        else if (lvl <= 0)
        {
          lvl   = 0;                          /* 到最暗后转折变亮 */
          s_dir = 1;
        }
        pwm_set((uint16_t)lvl);
      }
      break;
  }
#endif
}

/* --------------------------------------------------------------------------
 * 对外接口
 * ------------------------------------------------------------------------ */

void App_Init(void)
{
  s_ms          = 0u;
  s_key_event   = 0u;
  s_poll_ms     = 0u;
  s_key_armed   = 0u;
  s_key_holding = 0u;
  s_key_cnt     = 0u;
  s_level       = 0u;
  s_dir         = 1;
  s_blink_on    = 0u;

  /* EXTI0 / TIM6 的 NVIC 已在 CubeMX 生成的 MX_GPIO_Init()、HAL_TIM_Base_MspInit() 中使能 */

  if (HAL_TIM_Base_Start_IT(&htim6) != HAL_OK)              /* 1 ms 应用节拍 */
  {
    Error_Handler();
  }
  if (HAL_TIM_PWM_Start(&htim10, TIM_CHANNEL_1) != HAL_OK)  /* 启动 PWM 输出 */
  {
    Error_Handler();
  }

#if (APP_FIXED_DUTY_TEST)
  pwm_set(APP_FIXED_DUTY_VALUE);   /* 任务1：只输出固定比较值 */
#else
  effect_enter(APP_MODE_ALWAYS_ON);   /* 上电默认常亮 */
#endif
}

void App_Poll(void)
{
  uint32_t now = s_ms;

  /* 主循环可能比 1 ms 快很多，把服务频率限制在每毫秒一次 */
  if (now == s_poll_ms)
  {
    return;
  }
  s_poll_ms = now;

  /* 1) 取走 EXTI 记录的候选事件（短临界区） */
  if (key_take_event() != 0u)
  {
    s_key_armed = 1u;
    s_key_cnt   = 0u;
  }

  /* 2) 1 ms 采样 PE0，做消抖与模式切换 */
  key_sample_1ms();

  /* 3) 按时间条件更新 CCR1 */
  effect_update(now);
}

void App_OnMsTick(void)
{
  s_ms++;                     /* TIM6 每 1 ms 进入一次 */
}

void App_OnKeyEdge(void)
{
  s_key_event = 1u;           /* 只记录"有候选事件"，不消抖、不延时 */
}

uint32_t App_GetMs(void)
{
  return s_ms;
}

App_Mode_t App_GetMode(void)
{
  return s_mode;
}

/* --------------------------------------------------------------------------
 * HAL 回调（全工程只保留这一份同名回调）
 * EXTI0_IRQHandler / TIM6_DAC_IRQHandler 由 CubeMX 生成在 stm32f4xx_it.c 中，
 * 分别转到 HAL_GPIO_EXTI_IRQHandler() / HAL_TIM_IRQHandler()，再进入下面两个回调。
 * TIM10 只输出 PWM，不需要中断。
 * ------------------------------------------------------------------------ */

void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
  if (htim->Instance == TIM6)   /* 判断事件来源，避免多定时器共用回调时混淆 */
  {
    App_OnMsTick();
  }
}

void HAL_GPIO_EXTI_Callback(uint16_t GPIO_Pin)
{
  if (GPIO_Pin == K1_Pin)
  {
    App_OnKeyEdge();
  }
}
