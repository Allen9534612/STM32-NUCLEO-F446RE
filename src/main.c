#include <string.h>
#include <stdio.h>

#include "stm32f4xx_hal.h"

#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"

/* Not exposed by a public FreeRTOS header; implemented in the Cortex-M4F port. */
extern void xPortSysTickHandler(void);

/* Nucleo-F446RE: LD2 user LED on PA5, B1 user button on PC13 (active low). */
#define LED_PIN        GPIO_PIN_5
#define LED_GPIO_PORT  GPIOA
#define BTN_PIN        GPIO_PIN_13
#define BTN_GPIO_PORT  GPIOC

static UART_HandleTypeDef huart2;

static QueueHandle_t buttonEventQueue;
static SemaphoreHandle_t logMutex;

static void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART2_UART_Init(void);
static void LogLine(const char *msg);
void Error_Handler(void);

static void vBlinkTask(void *pvParameters) {
  (void)pvParameters;

  for (;;) {
    HAL_GPIO_TogglePin(LED_GPIO_PORT, LED_PIN);

    xSemaphoreTake(logMutex, portMAX_DELAY);
    LogLine("[Blink] heartbeat\r\n");
    xSemaphoreGive(logMutex);

    vTaskDelay(pdMS_TO_TICKS(500));
  }
}

static void vButtonTask(void *pvParameters) {
  (void)pvParameters;

  GPIO_PinState lastState = GPIO_PIN_SET;
  uint32_t pressCount = 0;

  for (;;) {
    GPIO_PinState state = HAL_GPIO_ReadPin(BTN_GPIO_PORT, BTN_PIN);
    if (lastState == GPIO_PIN_SET && state == GPIO_PIN_RESET) {
      pressCount++;
      xQueueSend(buttonEventQueue, &pressCount, 0);
    }
    lastState = state;

    vTaskDelay(pdMS_TO_TICKS(20)); /* simple debounce/poll interval */
  }
}

static void vLoggerTask(void *pvParameters) {
  (void)pvParameters;
  uint32_t count;
  char line[48];

  for (;;) {
    if (xQueueReceive(buttonEventQueue, &count, portMAX_DELAY) == pdPASS) {
      snprintf(line, sizeof(line), "[Logger] button pressed, count = %lu\r\n",
               (unsigned long)count);

      xSemaphoreTake(logMutex, portMAX_DELAY);
      LogLine(line);
      xSemaphoreGive(logMutex);
    }
  }
}

int main(void) {
  HAL_Init();
  SystemClock_Config();
  MX_GPIO_Init();
  MX_USART2_UART_Init();

  LogLine("\r\n[Boot] FreeRTOS on STM32Cube starting\r\n");

  logMutex = xSemaphoreCreateMutex();
  buttonEventQueue = xQueueCreate(8, sizeof(uint32_t));

  xTaskCreate(vBlinkTask, "Blink", configMINIMAL_STACK_SIZE * 2, NULL,
              tskIDLE_PRIORITY + 1, NULL);
  xTaskCreate(vButtonTask, "Button", configMINIMAL_STACK_SIZE * 2, NULL,
              tskIDLE_PRIORITY + 2, NULL);
  xTaskCreate(vLoggerTask, "Logger", configMINIMAL_STACK_SIZE * 4, NULL,
              tskIDLE_PRIORITY + 1, NULL);

  vTaskStartScheduler();

  /* vTaskStartScheduler() only returns if there is insufficient heap. */
  for (;;) {
  }
}

static void LogLine(const char *msg) {
  HAL_UART_Transmit(&huart2, (const uint8_t *)msg, strlen(msg), HAL_MAX_DELAY);
}

/* Clocks the MCU at 180 MHz from the 8 MHz HSE supplied by the ST-LINK MCO. */
static void SystemClock_Config(void) {
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_BYPASS;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLM = 4;
  RCC_OscInitStruct.PLL.PLLN = 180;
  RCC_OscInitStruct.PLL.PLLP = RCC_PLLP_DIV2;
  RCC_OscInitStruct.PLL.PLLQ = 7;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK) {
    Error_Handler();
  }

  if (HAL_PWREx_EnableOverDrive() != HAL_OK) {
    Error_Handler();
  }

  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                 RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV4;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV2;
  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_5) != HAL_OK) {
    Error_Handler();
  }
}

static void MX_GPIO_Init(void) {
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOC_CLK_ENABLE();

  HAL_GPIO_WritePin(LED_GPIO_PORT, LED_PIN, GPIO_PIN_RESET);

  GPIO_InitStruct.Pin = LED_PIN;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(LED_GPIO_PORT, &GPIO_InitStruct);

  GPIO_InitStruct.Pin = BTN_PIN;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(BTN_GPIO_PORT, &GPIO_InitStruct);
}

/* USART2 is routed to the ST-LINK virtual COM port (PA2=TX, PA3=RX). */
static void MX_USART2_UART_Init(void) {
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_USART2_CLK_ENABLE();

  GPIO_InitTypeDef GPIO_InitStruct = {0};
  GPIO_InitStruct.Pin = GPIO_PIN_2 | GPIO_PIN_3;
  GPIO_InitStruct.Mode = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF7_USART2;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  huart2.Instance = USART2;
  huart2.Init.BaudRate = 115200;
  huart2.Init.WordLength = UART_WORDLENGTH_8B;
  huart2.Init.StopBits = UART_STOPBITS_1;
  huart2.Init.Parity = UART_PARITY_NONE;
  huart2.Init.Mode = UART_MODE_TX_RX;
  huart2.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart2.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart2) != HAL_OK) {
    Error_Handler();
  }
}

void Error_Handler(void) {
  __disable_irq();
  while (1) {
  }
}

void vAssertCalled(const char *file, int line) {
  (void)file;
  (void)line;
  __disable_irq();
  while (1) {
  }
}

void vApplicationMallocFailedHook(void) { Error_Handler(); }

void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName) {
  (void)xTask;
  (void)pcTaskName;
  Error_Handler();
}

/*-----------------------------------------------------------
 * Cortex-M exception/interrupt vector handlers
 *----------------------------------------------------------*/
void NMI_Handler(void) {}

void HardFault_Handler(void) {
  while (1) {
  }
}

void MemManage_Handler(void) {
  while (1) {
  }
}

void BusFault_Handler(void) {
  while (1) {
  }
}

void UsageFault_Handler(void) {
  while (1) {
  }
}

void DebugMon_Handler(void) {}

/* SVC_Handler and PendSV_Handler are provided by the FreeRTOS Cortex-M4F
 * port via the vPortSVCHandler/xPortPendSVHandler aliases in FreeRTOSConfig.h. */

void SysTick_Handler(void) {
  HAL_IncTick();
  if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) {
    xPortSysTickHandler();
  }
}
