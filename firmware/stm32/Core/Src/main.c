/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  */
/* USER CODE END Header */

#include "main.h"
#include "mfrc522.h"
#include "secure_passport_stm32.h"
#include "../../Drivers/BSP/STM32F429I-Discovery/stm32f429i_discovery_lcd.h"
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define LCD_LINE_BOOT       0U
#define LCD_LINE_STATE      1U
#define LCD_LINE_VERSION    2U
#define LCD_LINE_TXCTRL     3U
#define LCD_LINE_SCAN       4U

/* ===== Handles ===== */
SPI_HandleTypeDef   hspi4;
UART_HandleTypeDef  huart1;
UART_HandleTypeDef  huart5;
DMA2D_HandleTypeDef hdma2d;
I2C_HandleTypeDef   hi2c3;
TIM_HandleTypeDef   htim1;
CRC_HandleTypeDef   hcrc;

/* ===== Prototypes ===== */
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_SPI4_Init(void);
static void MX_USART1_UART_Init(void);
static void MX_UART5_Init(void);
static void LCD_ShowLine(uint16_t line, const char *text);
static void Putty_PrintLine(const char *text);
void Error_Handler(void);

/* ===== MAIN ===== */
int main(void)
{
    HAL_Init();
    SystemClock_Config();

    MX_GPIO_Init();
    MX_USART1_UART_Init();
    MX_UART5_Init();
    MX_SPI4_Init();

    BSP_LCD_Init();
    BSP_LCD_LayerDefaultInit(LCD_FOREGROUND_LAYER, LCD_FRAME_BUFFER);
    BSP_LCD_SelectLayer(LCD_FOREGROUND_LAYER);
    BSP_LCD_SetFont(&Font16);
    BSP_LCD_SetBackColor(LCD_COLOR_BLACK);
    BSP_LCD_SetTextColor(LCD_COLOR_WHITE);
    BSP_LCD_Clear(LCD_COLOR_BLACK);

    LCD_ShowLine(LCD_LINE_BOOT, "SYSTEM STARTED");

    MFRC522_Init();
    LCD_ShowLine(LCD_LINE_STATE, "RFID READY");
    {
        uint8_t ver = MFRC522_ReadVersion();
        uint8_t txControl = MFRC522_GetTxControl();
        char lineBuf[48];

        (void)snprintf(lineBuf, sizeof(lineBuf), "VERSION: 0x%02X", ver);
        LCD_ShowLine(LCD_LINE_VERSION, lineBuf);
        Putty_PrintLine(lineBuf);

        (void)snprintf(lineBuf, sizeof(lineBuf), "TxControl: 0x%02X", txControl);
        LCD_ShowLine(LCD_LINE_TXCTRL, lineBuf);
        Putty_PrintLine(lineBuf);

        LCD_ShowLine(LCD_LINE_SCAN, "SCANNING...");
        Putty_PrintLine("SCANNING...");
    }

    /* Integrated secure flow (UID + PIN + OTP + AES + SHA256 + nonce R). */
    sp_ctx_t sp_ctx = {
        .putty_uart = &huart1,
        .esp_uart = &huart5,
        .lcd_line_cb = LCD_ShowLine,
        .green_led_port = GPIOG,
        .green_led_pin = GPIO_PIN_13,
        .red_led_port = GPIOG,
        .red_led_pin = GPIO_PIN_14
    };
    SP_Init(&sp_ctx);

    while (1)
    {
        SP_RunLoop(&sp_ctx);
    }

}

static void LCD_ShowLine(uint16_t line, const char *text)
{
    BSP_LCD_ClearStringLine(line);
    BSP_LCD_DisplayStringAtLine(line, (uint8_t *)text);
    Putty_PrintLine(text);
}

static void Putty_PrintLine(const char *text)
{
    char tx[128];
    int n;

    if (text == NULL) {
        return;
    }

    n = snprintf(tx, sizeof(tx), "%s\r\n", text);
    if (n <= 0) {
        return;
    }
    if (n >= (int)sizeof(tx)) {
        n = (int)sizeof(tx) - 1;
    }

    (void)HAL_UART_Transmit(&huart1, (uint8_t *)tx, (uint16_t)n, 100U);
}

/* ===== GPIO INIT ===== */
static void MX_GPIO_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStruct = {0};

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    /* On STM32F429I-DISCO, keep onboard MEMS deselected on SPI1 bus */
    HAL_GPIO_WritePin(GPIOC, GPIO_PIN_1, GPIO_PIN_SET);
    GPIO_InitStruct.Pin       = GPIO_PIN_1;
    GPIO_InitStruct.Mode      = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull      = GPIO_NOPULL;
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = 0;
    HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);
    /* RC522 SPI4 pins (PE2/PE5/PE6) are configured by HAL_SPI_MspInit */
    /* RFID CS = PB4 (HIGH), RFID RST = PB7 (LOW) */
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_4, GPIO_PIN_SET);
    HAL_GPIO_WritePin(GPIOB, GPIO_PIN_7, GPIO_PIN_RESET);
    GPIO_InitStruct.Pin       = GPIO_PIN_4 | GPIO_PIN_7;
    GPIO_InitStruct.Mode      = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull      = GPIO_NOPULL;
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = 0;
    HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);

    /* UART: PA9=TX  PA10=RX */
    GPIO_InitStruct.Pin       = GPIO_PIN_9 | GPIO_PIN_10;
    GPIO_InitStruct.Mode      = GPIO_MODE_AF_PP;
    GPIO_InitStruct.Pull      = GPIO_PULLUP;
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_HIGH;
    GPIO_InitStruct.Alternate = GPIO_AF7_USART1;
    HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

    /* LEDs: PG13=Green  PG14=Red */
    HAL_GPIO_WritePin(GPIOG, GPIO_PIN_13 | GPIO_PIN_14, GPIO_PIN_RESET);
    GPIO_InitStruct.Pin       = GPIO_PIN_13 | GPIO_PIN_14;
    GPIO_InitStruct.Mode      = GPIO_MODE_OUTPUT_PP;
    GPIO_InitStruct.Pull      = GPIO_NOPULL;
    GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_LOW;
    GPIO_InitStruct.Alternate = 0;
    HAL_GPIO_Init(GPIOG, &GPIO_InitStruct);
}

/* ===== SPI4 INIT ===== */
static void MX_SPI4_Init(void)
{
    __HAL_RCC_SPI4_CLK_ENABLE();

    hspi4.Instance               = SPI4;
    hspi4.Init.Mode              = SPI_MODE_MASTER;
    hspi4.Init.Direction         = SPI_DIRECTION_2LINES;
    hspi4.Init.DataSize          = SPI_DATASIZE_8BIT;
    hspi4.Init.CLKPolarity       = SPI_POLARITY_LOW;
    hspi4.Init.CLKPhase          = SPI_PHASE_1EDGE;
    hspi4.Init.NSS               = SPI_NSS_SOFT;
    hspi4.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_64;
    hspi4.Init.FirstBit          = SPI_FIRSTBIT_MSB;
    hspi4.Init.TIMode            = SPI_TIMODE_DISABLE;
    hspi4.Init.CRCCalculation    = SPI_CRCCALCULATION_DISABLE;
    hspi4.Init.CRCPolynomial     = 10;
    if (HAL_SPI_Init(&hspi4) != HAL_OK)
    {
        Error_Handler();
    }
}

/* ===== UART INIT ===== */
static void MX_USART1_UART_Init(void)
{
    __HAL_RCC_USART1_CLK_ENABLE();

    huart1.Instance          = USART1;
    huart1.Init.BaudRate     = 115200;
    huart1.Init.WordLength   = UART_WORDLENGTH_8B;
    huart1.Init.StopBits     = UART_STOPBITS_1;
    huart1.Init.Parity       = UART_PARITY_NONE;
    huart1.Init.Mode         = UART_MODE_TX_RX;
    huart1.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart1.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart1) != HAL_OK)
    {
        Error_Handler();
    }
}

static void MX_UART5_Init(void)
{
    __HAL_RCC_UART5_CLK_ENABLE();

    huart5.Instance          = UART5;
    huart5.Init.BaudRate     = 38400;
    huart5.Init.WordLength   = UART_WORDLENGTH_8B;
    huart5.Init.StopBits     = UART_STOPBITS_1;
    huart5.Init.Parity       = UART_PARITY_NONE;
    huart5.Init.Mode         = UART_MODE_TX_RX;
    huart5.Init.HwFlowCtl    = UART_HWCONTROL_NONE;
    huart5.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&huart5) != HAL_OK)
    {
        Error_Handler();
    }

    Putty_PrintLine("PUTTY USART1 READY");
}

/* ===== CLOCK ===== */
void SystemClock_Config(void)
{
    RCC_OscInitTypeDef RCC_OscInitStruct = {0};
    RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3);

    RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSE;
    RCC_OscInitStruct.HSEState       = RCC_HSE_ON;
    RCC_OscInitStruct.PLL.PLLState   = RCC_PLL_ON;
    RCC_OscInitStruct.PLL.PLLSource  = RCC_PLLSOURCE_HSE;
    RCC_OscInitStruct.PLL.PLLM       = 4;
    RCC_OscInitStruct.PLL.PLLN       = 72;
    RCC_OscInitStruct.PLL.PLLP       = RCC_PLLP_DIV2;
    RCC_OscInitStruct.PLL.PLLQ       = 3;
    if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
    {
        Error_Handler();
    }

    RCC_ClkInitStruct.ClockType      = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK |
                                       RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
    RCC_ClkInitStruct.SYSCLKSource   = RCC_SYSCLKSOURCE_PLLCLK;
    RCC_ClkInitStruct.AHBCLKDivider  = RCC_SYSCLK_DIV1;
    RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV2;
    RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_2) != HAL_OK)
    {
        Error_Handler();
    }
}

/* ===== TIM6 PERIOD ELAPSED ? HAL timebase ===== */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim)
{
    if (htim->Instance == TIM6)
    {
        HAL_IncTick();
    }
}

/* ===== ERROR HANDLER ===== */
void Error_Handler(void)
{
    __disable_irq();
    while (1)
    {
    }
}

#ifdef USE_FULL_ASSERT
void assert_failed(uint8_t *file, uint32_t line)
{
}
#endif


















