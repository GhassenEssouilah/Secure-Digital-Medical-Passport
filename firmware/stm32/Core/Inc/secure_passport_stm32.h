#ifndef SECURE_PASSPORT_STM32_H
#define SECURE_PASSPORT_STM32_H

#include "main.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Secure Digital Medical Passport System (STM32 side)
 * - RC522 UID read
 * - PIN and OTP input from PuTTY (USART1)
 * - OTP request + verify exchange with ESP32 (UART5)
 * - SHA256(UID + PIN + OTP + R)
 * - AES-128-CBC encryption of JSON payload
 * - LCD + LED status update hooks
 */

#define SP_UID_MAX_HEX_LEN      20U   /* up to 10 bytes UID */
#define SP_PIN_MAX_LEN          6U
#define SP_OTP_LEN              6U
#define SP_NONCE_MAX_LEN        11U   /* uint32 decimal string */
#define SP_HASH_HEX_LEN         64U
#define SP_AES_KEY_LEN          16U
#define SP_AES_IV_LEN           16U
#define SP_AES_MAX_PLAIN_LEN    192U
#define SP_AES_MAX_CIPHER_LEN   208U

typedef enum
{
    SP_OK = 0,
    SP_ERR,
    SP_TIMEOUT,
    SP_DENIED
} sp_status_t;

typedef void (*sp_lcd_line_fn_t)(uint16_t line, const char *text);

typedef struct
{
    UART_HandleTypeDef *putty_uart;    /* usually USART1 */
    UART_HandleTypeDef *esp_uart;      /* usually UART5   */
    sp_lcd_line_fn_t lcd_line_cb;      /* optional        */
    GPIO_TypeDef *green_led_port;      /* LD3             */
    uint16_t green_led_pin;
    GPIO_TypeDef *red_led_port;        /* LD4             */
    uint16_t red_led_pin;
} sp_ctx_t;

void SP_Init(sp_ctx_t *ctx);
void SP_RunLoop(sp_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* SECURE_PASSPORT_STM32_H */

