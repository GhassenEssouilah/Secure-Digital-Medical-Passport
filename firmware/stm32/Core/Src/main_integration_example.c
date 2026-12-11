/*
 * main_integration_example.c
 *
 * How to integrate secure_passport_stm32.c into your existing CubeIDE main.c.
 * Copy only the relevant parts into USER CODE sections in your real project.
 */

#include "main.h"
#include "mfrc522.h"
#include "secure_passport_stm32.h"
#include "../../Drivers/BSP/STM32F429I-Discovery/stm32f429i_discovery_lcd.h"

extern UART_HandleTypeDef huart1; /* PuTTY (USART1) */
extern UART_HandleTypeDef huart5; /* ESP32 (UART5)  */

static void App_LCD_Line(uint16_t line, const char *text)
{
    BSP_LCD_ClearStringLine(line);
    BSP_LCD_DisplayStringAtLine(line, (uint8_t *)text);
}

void APP_StartSecurePassportDemo(void)
{
    static sp_ctx_t ctx;

    BSP_LCD_Init();
    BSP_LCD_LayerDefaultInit(LCD_FOREGROUND_LAYER, LCD_FRAME_BUFFER);
    BSP_LCD_SelectLayer(LCD_FOREGROUND_LAYER);
    BSP_LCD_SetBackColor(LCD_COLOR_BLACK);
    BSP_LCD_SetTextColor(LCD_COLOR_WHITE);
    BSP_LCD_SetFont(&Font16);
    BSP_LCD_Clear(LCD_COLOR_BLACK);

    MFRC522_Init();

    ctx.putty_uart = &huart1;
    ctx.esp_uart = &huart5;
    ctx.lcd_line_cb = App_LCD_Line;
    ctx.green_led_port = GPIOG;
    ctx.green_led_pin = GPIO_PIN_13;
    ctx.red_led_port = GPIOG;
    ctx.red_led_pin = GPIO_PIN_14;

    SP_Init(&ctx);

    while (1)
    {
        SP_RunLoop(&ctx);
    }
}
