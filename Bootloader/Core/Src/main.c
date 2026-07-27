/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include <stdio.h>
#include <string.h>
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define APP_ADDR        0x08004000U
#define APP_MAX_SIZE    0xC000U       /* 48KB */
#define FLASH_PAGE_SIZE 0x400U        /* 1KB per page */
#define PACKET_SIZE     1024U         /* 每包 1024 字节 */
#define BOOT_VERSION    "2.0"
#define MAX_RETRY       3             /* 升级最多重试 3 次 */
/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
UART_HandleTypeDef huart1;

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_USART1_UART_Init(void);
/* USER CODE BEGIN PFP */
void JumpToApp(uint32_t app_addr);
HAL_StatusTypeDef Flash_ErasePagesForApp(uint32_t size);
HAL_StatusTypeDef Flash_WriteData(uint32_t addr, uint8_t *data, uint32_t len);
uint32_t CRC32_Calculate(uint8_t *data, uint32_t len);
uint32_t CRC32_CalculateFlash(uint32_t addr, uint32_t len);
void Bootloader_Upgrade(void);
/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
typedef void (*pFunction)(void);

  void JumpToApp(uint32_t app_addr)
  {
      uint32_t app_msp;       /* App 的栈顶地址 */
      pFunction app_reset;    /* App 的 Reset_Handler 地址 */

      /* 检查 App 区第一个字（MSP）是否合法
       * MSP 应该指向 RAM：0x20000000 ~ 0x20005000 */
      app_msp = *(__IO uint32_t*)app_addr;
      if ((app_msp & 0x2FFE0000) != 0x20000000)
      {
          /* App 区是空的或者数据损坏，不跳转 */
          return;
      }

      /* 关闭所有中断，防止跳转过程被打断 */
      __disable_irq();

      /* 关闭所有已使能的外设（避免 App 启动时被旧中断干扰） */
      HAL_DeInit();

      /* 设置主栈指针为 App 的 MSP */
      __set_MSP(app_msp);

      /* 取 App 的 Reset_Handler 地址（向量表第二个字） */
      app_reset = (pFunction) *(__IO uint32_t*)(app_addr + 4);

      /* 跳转！从此不再回来 */
      app_reset();
  }

/* ---------- Flash 擦除 ---------- */
HAL_StatusTypeDef Flash_ErasePagesForApp(uint32_t size)
{
    FLASH_EraseInitTypeDef erase;
    uint32_t page_error = 0;
    uint32_t pages = (size + FLASH_PAGE_SIZE - 1) / FLASH_PAGE_SIZE;

    erase.TypeErase   = FLASH_TYPEERASE_PAGES;
    erase.PageAddress = APP_ADDR;
    erase.NbPages     = pages;

    HAL_FLASH_Unlock();
    HAL_StatusTypeDef st = HAL_FLASHEx_Erase(&erase, &page_error);
    HAL_FLASH_Lock();
    return st;
}

/* ---------- Flash 写入 ---------- */
HAL_StatusTypeDef Flash_WriteData(uint32_t addr, uint8_t *data, uint32_t len)
{
    HAL_FLASH_Unlock();
    for (uint32_t i = 0; i < len; i += 2)
    {
        uint16_t half_word = data[i] | (data[i+1] << 8);
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_HALFWORD, addr + i, half_word) != HAL_OK)
        {
            HAL_FLASH_Lock();
            return HAL_ERROR;
        }
    }
    HAL_FLASH_Lock();
    return HAL_OK;
}

/* ---------- CRC32 计算（软件实现） ---------- */
uint32_t CRC32_Calculate(uint8_t *data, uint32_t len)
{
    uint32_t crc = 0xFFFFFFFF;
    for (uint32_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (int j = 0; j < 8; j++)
        {
            if (crc & 1)
                crc = (crc >> 1) ^ 0xEDB88320;
            else
                crc >>= 1;
        }
    }
    return crc ^ 0xFFFFFFFF;
}

/* 从 Flash 地址直接算 CRC（验证已写入的数据） */
uint32_t CRC32_CalculateFlash(uint32_t addr, uint32_t len)
{
    return CRC32_Calculate((uint8_t*)addr, len);
}

/* ---------- 升级主流程（含 CRC 校验） ---------- */
void Bootloader_Upgrade(void)
{
    char buf[64];
    uint8_t packet[PACKET_SIZE];
    uint32_t fw_size = 0;
    uint32_t received = 0;
    uint32_t write_addr = APP_ADDR;

    /* Step 1: 等 PC 发固件大小（READY 已在外层发出） */

    /* Step 2: 接收 4 字节固件大小（小端） */
    uint8_t size_buf[4];
    if (HAL_UART_Receive(&huart1, size_buf, 4, 10000) != HAL_OK)
    {
        sprintf(buf, "ERROR: No size received\n");
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
        return;
    }
    fw_size = size_buf[0] | (size_buf[1]<<8) | (size_buf[2]<<16) | (size_buf[3]<<24);

    if (fw_size == 0 || fw_size > APP_MAX_SIZE)
    {
        sprintf(buf, "ERROR: Invalid size %lu\n", (unsigned long)fw_size);
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
        return;
    }

    /* Step 2.5: 接收 4 字节 CRC32 */
    uint32_t expected_crc = 0;
    uint8_t crc_buf[4];
    if (HAL_UART_Receive(&huart1, crc_buf, 4, 5000) != HAL_OK)
    {
        sprintf(buf, "ERROR: No CRC received\n");
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
        return;
    }
    expected_crc = crc_buf[0] | (crc_buf[1]<<8) | (crc_buf[2]<<16) | (crc_buf[3]<<24);

    sprintf(buf, "FW: %lu bytes, CRC: 0x%08lX\n",
            (unsigned long)fw_size, (unsigned long)expected_crc);
    HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);

    /* Step 3: 擦除 App 区域 */
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_RESET); /* LED 亮 */
    if (Flash_ErasePagesForApp(fw_size) != HAL_OK)
    {
        sprintf(buf, "ERROR: Erase failed\n");
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
        return;
    }
    sprintf(buf, "ERASE_OK\n");
    HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);

    /* Step 4: 逐包接收并写入 */
    while (received < fw_size)
    {
        uint32_t to_recv = fw_size - received;
        if (to_recv > PACKET_SIZE) to_recv = PACKET_SIZE;

        /* 如果最后一包不足 1024，补齐到偶数（Flash 写半字需要） */
        uint32_t actual_recv = to_recv;
        if (actual_recv % 2 != 0) actual_recv++;

        if (HAL_UART_Receive(&huart1, packet, to_recv, 15000) != HAL_OK)
        {
            sprintf(buf, "ERROR: Receive timeout\n");
            HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
            return;
        }

        /* 补 0xFF（最后一包可能不满） */
        if (to_recv < actual_recv)
            packet[to_recv] = 0xFF;

        if (Flash_WriteData(write_addr, packet, actual_recv) != HAL_OK)
        {
            sprintf(buf, "ERROR: Write failed at 0x%08lX\n", (unsigned long)write_addr);
            HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
            return;
        }

        received += to_recv;
        write_addr += actual_recv;

        /* 每包确认 */
        sprintf(buf, "OK %lu/%lu\n", (unsigned long)received, (unsigned long)fw_size);
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);

        HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13); /* LED 闪表示进度 */
    }

    /* Step 5: CRC 校验 */
    uint32_t actual_crc = CRC32_CalculateFlash(APP_ADDR, fw_size);
    if (actual_crc != expected_crc)
    {
        sprintf(buf, "VERIFY_FAIL 0x%08lX!=0x%08lX\n",
                (unsigned long)actual_crc, (unsigned long)expected_crc);
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);

        /* 校验失败：擦掉坏固件，防止下次上电跳转到损坏的 App */
        Flash_ErasePagesForApp(fw_size);

        sprintf(buf, "Bad firmware erased. Retry.\n");
        HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
        return;
    }

    /* Step 6: 校验通过，跳转 App */
    sprintf(buf, "VERIFY_OK\n");
    HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
    sprintf(buf, "DONE\n");
    HAL_UART_Transmit(&huart1, (uint8_t*)buf, strlen(buf), 100);
    HAL_Delay(100);

    JumpToApp(APP_ADDR);
}
/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{
  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_USART1_UART_Init();
  /* USER CODE BEGIN 2 */
  char uart_buf[80];
  uint8_t rx_byte = 0;
  uint8_t upgrade_flag = 0;

  sprintf(uart_buf, "\r\n==== STM32 Bootloader v%s ====\r\n", BOOT_VERSION);
  HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);

  /* 检查 App 是否存在 */
  uint32_t app_msp = *(__IO uint32_t*)APP_ADDR;
  if ((app_msp & 0x2FFE0000) == 0x20000000)
      sprintf(uart_buf, "App detected at 0x%08lX\r\n", (unsigned long)APP_ADDR);
  else
      sprintf(uart_buf, "No valid App found.\r\n");
  HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);

  sprintf(uart_buf, "Send 'U' within 3s to upgrade...\r\n");
  HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);

  /* LED 慢闪 = 等待中 */
  for (int i = 0; i < 6; i++)
  {
      HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);
      if (HAL_UART_Receive(&huart1, &rx_byte, 1, 500) == HAL_OK)
      {
          if (rx_byte == 'U' || rx_byte == 'u')
          {
              upgrade_flag = 1;
              break;
          }
      }
  }

  if (upgrade_flag)
  {
      sprintf(uart_buf, "Entering upgrade mode...\r\n");
      HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);

      /* 重试机制：最多 MAX_RETRY 次 */
      for (int retry = 0; retry < MAX_RETRY; retry++)
      {
          Bootloader_Upgrade();
          /* 如果 Upgrade 返回了，说明失败了 */
          sprintf(uart_buf, "Retry %d/%d...\r\n", retry + 1, MAX_RETRY);
          HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);

          /* 失败后 LED 超快闪 2 秒提示 */
          for (int k = 0; k < 20; k++) {
              HAL_GPIO_TogglePin(GPIOC, GPIO_PIN_13);
              HAL_Delay(50);
          }

          sprintf(uart_buf, "READY\n");
          HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);
      }

      sprintf(uart_buf, "Max retries reached. Halted.\r\n");
      HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);
      /* 重试用尽，停在 Bootloader */
  }
  else
  {
      if ((app_msp & 0x2FFE0000) == 0x20000000)
      {
          sprintf(uart_buf, "Jumping to App...\r\n\r\n");
          HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);
          HAL_GPIO_WritePin(GPIOC, GPIO_PIN_13, GPIO_PIN_SET); /* LED 灭 */
          HAL_Delay(10);
          JumpToApp(APP_ADDR);
      }
      else
      {
          sprintf(uart_buf, "No App! Waiting for upgrade...\r\n");
          HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);
          /* 无 App 时自动进入升级模式 */
          for (int retry = 0; retry < MAX_RETRY; retry++)
          {
              sprintf(uart_buf, "READY\n");
              HAL_UART_Transmit(&huart1, (uint8_t*)uart_buf, strlen(uart_buf), 100);
              Bootloader_Upgrade();
          }
      }
  }
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
  /* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
  RCC_OscInitStruct.HSEState = RCC_HSE_ON;
  RCC_OscInitStruct.HSEPredivValue = RCC_HSE_PREDIV_DIV1;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLLSOURCE_HSE;
  RCC_OscInitStruct.PLL.PLLMUL = RCC_PLL_MUL9;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief USART1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_USART1_UART_Init(void)
{

  /* USER CODE BEGIN USART1_Init 0 */

  /* USER CODE END USART1_Init 0 */

  /* USER CODE BEGIN USART1_Init 1 */

  /* USER CODE END USART1_Init 1 */
  huart1.Instance = USART1;
  huart1.Init.BaudRate = 115200;
  huart1.Init.WordLength = UART_WORDLENGTH_8B;
  huart1.Init.StopBits = UART_STOPBITS_1;
  huart1.Init.Parity = UART_PARITY_NONE;
  huart1.Init.Mode = UART_MODE_TX_RX;
  huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
  huart1.Init.OverSampling = UART_OVERSAMPLING_16;
  if (HAL_UART_Init(&huart1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN USART1_Init 2 */

  /* USER CODE END USART1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
/* USER CODE BEGIN MX_GPIO_Init_1 */
/* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOD_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, GPIO_PIN_13, GPIO_PIN_RESET);

  /*Configure GPIO pin : PA13 */
  GPIO_InitStruct.Pin = GPIO_PIN_13;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

/* USER CODE BEGIN MX_GPIO_Init_2 */
/* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}

#ifdef  USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
