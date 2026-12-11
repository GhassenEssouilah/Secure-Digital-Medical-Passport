#include "secure_passport_stm32.h"
#include "mfrc522.h"
#include "aes.h"
#include "tiny_sha256.h"
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifdef HAL_RNG_MODULE_ENABLED
extern RNG_HandleTypeDef hrng;
#endif

#if defined(__has_include)
#  if __has_include("secrets.h")
#    include "secrets.h"
#  endif
#endif
#ifndef SP_AES_KEY_LITERAL
#  include "secrets.example.h"
#  warning "Using placeholder AES key from secrets.example.h; create Core/Inc/secrets.h before deployment."
#endif

static const uint8_t k_aes_key[SP_AES_KEY_LEN] = SP_AES_KEY_LITERAL;
/* Flow modes:
 * 1 = Step-1 UID+PIN only
 * 2 = Step-2 OTP only (no PIN, no AES/SHA)
 * 3 = Full secure flow UID+PIN+OTP+AES+SHA256
 */
#define SP_FLOW_STEP_UID_PIN   1
#define SP_FLOW_STEP_OTP_ONLY  2
#define SP_FLOW_FULL_SECURE    3
#define SP_OTP_RETRY_WINDOW_MS 180000U
/* Change this one value to select the test stage. */
#define SP_FLOW_MODE SP_FLOW_FULL_SECURE

static void sp_log(sp_ctx_t *ctx, const char *fmt, ...)
{
    char line[160];
    va_list ap;
    int n;

    if (ctx == NULL || ctx->putty_uart == NULL || fmt == NULL)
    {
        return;
    }

    va_start(ap, fmt);
    n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0)
    {
        return;
    }
    if (n >= (int)sizeof(line))
    {
        n = (int)sizeof(line) - 1;
    }
    (void)HAL_UART_Transmit(ctx->putty_uart, (uint8_t *)line, (uint16_t)n, 200U);
}

static void sp_ui(sp_ctx_t *ctx, uint16_t line, const char *msg)
{
    if (ctx == NULL || msg == NULL)
    {
        return;
    }
    if (ctx->lcd_line_cb != NULL)
    {
        ctx->lcd_line_cb(line, msg);
    }
    sp_log(ctx, "%s\r\n", msg);
}

static void sp_led_ok(sp_ctx_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }
    if (ctx->green_led_port != NULL)
    {
        HAL_GPIO_WritePin(ctx->green_led_port, ctx->green_led_pin, GPIO_PIN_SET);
    }
    if (ctx->red_led_port != NULL)
    {
        HAL_GPIO_WritePin(ctx->red_led_port, ctx->red_led_pin, GPIO_PIN_RESET);
    }
}

static void sp_led_err(sp_ctx_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }
    if (ctx->green_led_port != NULL)
    {
        HAL_GPIO_WritePin(ctx->green_led_port, ctx->green_led_pin, GPIO_PIN_RESET);
    }
    if (ctx->red_led_port != NULL)
    {
        HAL_GPIO_WritePin(ctx->red_led_port, ctx->red_led_pin, GPIO_PIN_SET);
    }
}

static void sp_led_off(sp_ctx_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }
    if (ctx->green_led_port != NULL)
    {
        HAL_GPIO_WritePin(ctx->green_led_port, ctx->green_led_pin, GPIO_PIN_RESET);
    }
    if (ctx->red_led_port != NULL)
    {
        HAL_GPIO_WritePin(ctx->red_led_port, ctx->red_led_pin, GPIO_PIN_RESET);
    }
}

static void bytes_to_hex(const uint8_t *in, size_t in_len, char *out_hex)
{
    static const char lut[] = "0123456789ABCDEF";
    size_t i;
    for (i = 0; i < in_len; i++)
    {
        out_hex[2U * i] = lut[(in[i] >> 4) & 0x0F];
        out_hex[(2U * i) + 1U] = lut[in[i] & 0x0F];
    }
    out_hex[2U * in_len] = '\0';
}

/*
 * Hardware TRNG on STM32F429xx (AHB2 RNG peripheral, clocked by 48 MHz PLL48CLK).
 * CubeMX HAL RNG driver files were omitted from Drivers/, so CMSIS registers are
 * used directly. No software PRNG fallback is permitted for cryptographic keys/IVs/nonces.
 */
static uint8_t s_rng_ready = 0U;
static uint32_t s_rng_last = 0U;

static HAL_StatusTypeDef sp_hw_rng_init(void)
{
    uint32_t start = HAL_GetTick();

    __HAL_RCC_RNG_CLK_ENABLE();
    RNG->CR = 0U;
    RNG->SR = 0U;
    RNG->CR = RNG_CR_RNGEN;

    while ((RNG->SR & RNG_SR_DRDY) == 0U)
    {
        if ((RNG->SR & (RNG_SR_CECS | RNG_SR_SECS)) != 0U)
        {
            RNG->CR = 0U;
            return HAL_ERROR;
        }
        if ((HAL_GetTick() - start) > 25U)
        {
            return HAL_TIMEOUT;
        }
    }

    /* Per STM32F4 reference manual: discard first generated word and save as seed check. */
    s_rng_last = RNG->DR;
    s_rng_ready = 1U;
    return HAL_OK;
}

static HAL_StatusTypeDef sp_hw_rng_u32(uint32_t *out)
{
    uint32_t start;
    uint32_t val;

    if (out == NULL)
    {
        return HAL_ERROR;
    }

    if (s_rng_ready == 0U)
    {
        HAL_StatusTypeDef init_st = sp_hw_rng_init();
        if (init_st != HAL_OK)
        {
            return init_st;
        }
    }

    start = HAL_GetTick();
    while ((RNG->SR & RNG_SR_DRDY) == 0U)
    {
        if ((RNG->SR & (RNG_SR_CECS | RNG_SR_SECS)) != 0U)
        {
            s_rng_ready = 0U;
            RNG->CR = 0U;
            return HAL_ERROR;
        }
        if ((HAL_GetTick() - start) > 25U)
        {
            return HAL_TIMEOUT;
        }
    }

    val = RNG->DR;
    if (val == s_rng_last || val == 0U)
    {
        /* Re-poll once if identical or zero (FIPS 140-2 continuous RNG test). */
        start = HAL_GetTick();
        while ((RNG->SR & RNG_SR_DRDY) == 0U)
        {
            if ((RNG->SR & (RNG_SR_CECS | RNG_SR_SECS)) != 0U || (HAL_GetTick() - start) > 25U)
            {
                return HAL_ERROR;
            }
        }
        val = RNG->DR;
        if (val == s_rng_last)
        {
            return HAL_ERROR;
        }
    }

    s_rng_last = val;
    *out = val;
    return HAL_OK;
}

static HAL_StatusTypeDef sp_fill_random(uint8_t *buf, size_t len)
{
    size_t i = 0;

    if (buf == NULL)
    {
        return HAL_ERROR;
    }

    while (i < len)
    {
        uint32_t r = 0U;
        size_t j;
        HAL_StatusTypeDef st = sp_hw_rng_u32(&r);
        if (st != HAL_OK)
        {
            return st;
        }
        for (j = 0; j < 4 && i < len; j++, i++)
        {
            buf[i] = (uint8_t)(r >> (8U * j));
        }
    }
    return HAL_OK;
}

static void uart_flush(UART_HandleTypeDef *uart)
{
    uint8_t dump;
    if (uart == NULL)
    {
        return;
    }
    while (HAL_UART_Receive(uart, &dump, 1U, 2U) == HAL_OK)
    {
    }
}

static void send_uid_scan(sp_ctx_t *ctx, const char *uid)
{
    char tx[48];
    int n;

    if (ctx == NULL || ctx->esp_uart == NULL || uid == NULL || uid[0] == '\0')
    {
        return;
    }

    n = snprintf(tx, sizeof(tx), "UID:%s\r\n", uid);
    if (n <= 0 || n >= (int)sizeof(tx))
    {
        return;
    }

    (void)HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)tx, (uint16_t)n, 200U);
}

static void send_pin_progress(sp_ctx_t *ctx, const char *uid, uint8_t count)
{
    char tx[64];
    int n;

    if (ctx == NULL || ctx->esp_uart == NULL || uid == NULL || uid[0] == '\0')
    {
        return;
    }

    n = snprintf(tx, sizeof(tx), "PIN_PROGRESS:%s:%u\r\n", uid, (unsigned int)count);
    if (n <= 0 || n >= (int)sizeof(tx))
    {
        return;
    }

    (void)HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)tx, (uint16_t)n, 120U);
}

static void send_otp_progress(sp_ctx_t *ctx, const char *uid, uint8_t count)
{
    char tx[64];
    int n;

    if (ctx == NULL || ctx->esp_uart == NULL || uid == NULL || uid[0] == '\0')
    {
        return;
    }

    n = snprintf(tx, sizeof(tx), "OTP_PROGRESS:%s:%u\r\n", uid, (unsigned int)count);
    if (n <= 0 || n >= (int)sizeof(tx))
    {
        return;
    }

    (void)HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)tx, (uint16_t)n, 120U);
}

static HAL_StatusTypeDef read_pin_with_progress(sp_ctx_t *ctx,
                                                const char *uid,
                                                char *out,
                                                uint16_t out_size,
                                                uint32_t timeout_ms,
                                                uint8_t min_len,
                                                uint8_t max_len)
{
    uint32_t start = HAL_GetTick();
    uint16_t idx = 0U;
    uint8_t ch;

    if (ctx == NULL || uid == NULL || out == NULL || out_size < 2U || ctx->putty_uart == NULL)
    {
        return HAL_ERROR;
    }

    send_pin_progress(ctx, uid, 0U);

    while ((HAL_GetTick() - start) < timeout_ms)
    {
        if (HAL_UART_Receive(ctx->putty_uart, &ch, 1U, 20U) != HAL_OK)
        {
            continue;
        }

        if (ch == '\r' || ch == '\n')
        {
            if (idx >= min_len)
            {
                out[idx] = '\0';
                (void)HAL_UART_Transmit(ctx->putty_uart, (uint8_t *)"\r\n", 2U, 20U);
                return HAL_OK;
            }
            continue;
        }

        if (ch == '\b' || ch == 127U)
        {
            if (idx > 0U)
            {
                idx--;
                send_pin_progress(ctx, uid, (uint8_t)idx);
            }
            continue;
        }

        if (isdigit(ch) != 0 && idx < (out_size - 1U) && idx < max_len)
        {
            out[idx++] = (char)ch;
            (void)HAL_UART_Transmit(ctx->putty_uart, &ch, 1U, 20U);
            send_pin_progress(ctx, uid, (uint8_t)idx);
        }
    }

    out[0] = '\0';
    return HAL_TIMEOUT;
}

static HAL_StatusTypeDef read_otp_with_progress(sp_ctx_t *ctx,
                                                const char *uid,
                                                char *out,
                                                uint16_t out_size,
                                                uint32_t timeout_ms,
                                                uint8_t min_len,
                                                uint8_t max_len)
{
    uint32_t start = HAL_GetTick();
    uint16_t idx = 0U;
    uint8_t ch;

    if (ctx == NULL || uid == NULL || out == NULL || out_size < 2U || ctx->putty_uart == NULL)
    {
        return HAL_ERROR;
    }

    send_otp_progress(ctx, uid, 0U);

    while ((HAL_GetTick() - start) < timeout_ms)
    {
        if (HAL_UART_Receive(ctx->putty_uart, &ch, 1U, 20U) != HAL_OK)
        {
            continue;
        }

        if (ch == '\r' || ch == '\n')
        {
            if (idx >= min_len)
            {
                out[idx] = '\0';
                (void)HAL_UART_Transmit(ctx->putty_uart, (uint8_t *)"\r\n", 2U, 20U);
                return HAL_OK;
            }
            continue;
        }

        if (ch == '\b' || ch == 127U)
        {
            if (idx > 0U)
            {
                idx--;
                send_otp_progress(ctx, uid, (uint8_t)idx);
            }
            continue;
        }

        if (isdigit(ch) != 0 && idx < (out_size - 1U) && idx < max_len)
        {
            out[idx++] = (char)ch;
            (void)HAL_UART_Transmit(ctx->putty_uart, &ch, 1U, 20U);
            send_otp_progress(ctx, uid, (uint8_t)idx);
        }
    }

    out[0] = '\0';
    return HAL_TIMEOUT;
}

static HAL_StatusTypeDef uart_read_token(UART_HandleTypeDef *uart,
                                         char *out,
                                         uint16_t out_size,
                                         uint32_t timeout_ms)
{
    uint32_t start = HAL_GetTick();
    char line[128];
    uint16_t idx = 0U;
    uint8_t ch;
    const char *p;

    if (uart == NULL || out == NULL || out_size < 2U)
    {
        return HAL_ERROR;
    }
    memset(line, 0, sizeof(line));

    while ((HAL_GetTick() - start) < timeout_ms)
    {
        if (HAL_UART_Receive(uart, &ch, 1U, 5U) != HAL_OK)
        {
            continue;
        }

        if (ch == '\r' || ch == '\n')
        {
            if (idx == 0U)
            {
                continue;
            }

            line[idx] = '\0';
            p = strstr(line, "ACK:");
            if (p == NULL)
            {
                p = strstr(line, "NACK:");
            }

            if (p != NULL)
            {
                size_t plen = strlen(p);
                /* Ignore incomplete tokens like bare "ACK:" or "NACK:". */
                if (plen > 5U)
                {
                    (void)snprintf(out, out_size, "%s", p);
                    return HAL_OK;
                }
            }

            idx = 0U;
            memset(line, 0, sizeof(line));
            continue;
        }

        if (ch < 32U || ch > 126U)
        {
            continue;
        }

        if (idx < (uint16_t)(sizeof(line) - 1U))
        {
            line[idx++] = (char)ch;
        }
        else
        {
            idx = 0U;
            memset(line, 0, sizeof(line));
        }
    }

    out[0] = '\0';
    return HAL_TIMEOUT;
}

static HAL_StatusTypeDef read_uid_hex_from_rc522(char *uid_hex, uint16_t uid_hex_size)
{
    uint8_t uid[10];
    uint8_t uid_len = 0U;
    uint8_t i;
    int pos = 0;

    if (uid_hex == NULL || uid_hex_size < 3U)
    {
        return HAL_ERROR;
    }

    if (MFRC522_ReadCardUID(uid, &uid_len) != MI_OK || uid_len == 0U)
    {
        return HAL_ERROR;
    }

    for (i = 0U; i < uid_len && pos < ((int)uid_hex_size - 2); i++)
    {
        pos += snprintf(&uid_hex[pos], (size_t)uid_hex_size - (size_t)pos, "%02X", uid[i]);
    }
    uid_hex[uid_hex_size - 1U] = '\0';
    return HAL_OK;
}

static size_t pkcs7_pad(uint8_t *buf, size_t len, size_t block_size, size_t max_len)
{
    size_t pad_len;
    size_t i;
    if (block_size == 0U)
    {
        return 0U;
    }
    pad_len = block_size - (len % block_size);
    if (pad_len == 0U)
    {
        pad_len = block_size;
    }
    if ((len + pad_len) > max_len)
    {
        return 0U;
    }
    for (i = 0U; i < pad_len; i++)
    {
        buf[len + i] = (uint8_t)pad_len;
    }
    return len + pad_len;
}

static HAL_StatusTypeDef build_verify_frame(const char *uid,
                                            const char *pin,
                                            const char *otp,
                                            char *frame_out,
                                            uint16_t frame_out_size)
{
    char nonce_str[SP_NONCE_MAX_LEN];
    char hash_input[96];
    char hash_hex[SP_HASH_HEX_LEN + 1U];
    uint8_t hash_bin[32];

    char json_plain[SP_AES_MAX_PLAIN_LEN];
    uint8_t cipher[SP_AES_MAX_CIPHER_LEN];
    uint8_t iv[SP_AES_IV_LEN];
    char iv_hex[(SP_AES_IV_LEN * 2U) + 1U];
    char cipher_hex[(SP_AES_MAX_CIPHER_LEN * 2U) + 1U];
    size_t plain_len;
    size_t cipher_len;
    uint32_t nonce;

    sha256_ctx_t sha;
    struct AES_ctx aes;
    int n;

    if (uid == NULL || pin == NULL || otp == NULL || frame_out == NULL)
    {
        return HAL_ERROR;
    }

    if (sp_hw_rng_u32(&nonce) != HAL_OK)
    {
        return HAL_ERROR;
    }
    (void)snprintf(nonce_str, sizeof(nonce_str), "%lu", (unsigned long)nonce);

    /* Integrity hash: SHA256(UID + PIN + OTP + R). */
    (void)snprintf(hash_input, sizeof(hash_input), "%s%s%s%s", uid, pin, otp, nonce_str);
    sha256_init(&sha);
    sha256_update(&sha, (const uint8_t *)hash_input, strlen(hash_input));
    sha256_final(&sha, hash_bin);
    bytes_to_hex(hash_bin, sizeof(hash_bin), hash_hex);

    n = snprintf(json_plain,
                 sizeof(json_plain),
                 "{\"uid\":\"%s\",\"pin\":\"%s\",\"otp\":\"%s\",\"R\":\"%s\",\"hash\":\"%s\"}",
                 uid,
                 pin,
                 otp,
                 nonce_str,
                 hash_hex);
    if (n <= 0 || (size_t)n >= sizeof(json_plain))
    {
        return HAL_ERROR;
    }

    plain_len = (size_t)n;
    memcpy(cipher, json_plain, plain_len);
    cipher_len = pkcs7_pad(cipher, plain_len, AES_BLOCKLEN, sizeof(cipher));
    if (cipher_len == 0U)
    {
        return HAL_ERROR;
    }

    if (sp_fill_random(iv, sizeof(iv)) != HAL_OK)
    {
        return HAL_ERROR;
    }
    AES_init_ctx_iv(&aes, k_aes_key, iv);
    AES_CBC_encrypt_buffer(&aes, cipher, cipher_len);

    bytes_to_hex(iv, sizeof(iv), iv_hex);
    bytes_to_hex(cipher, cipher_len, cipher_hex);

    n = snprintf(frame_out,
                 frame_out_size,
                 "VERIFY:%s:%s\r\n",
                 iv_hex,
                 cipher_hex);

    if (n <= 0 || n >= (int)frame_out_size)
    {
        return HAL_ERROR;
    }
    return HAL_OK;
}

static sp_status_t request_otp(sp_ctx_t *ctx, const char *uid)
{
    char tx[64];
    char ack[128];
    int n;

    if (ctx == NULL || uid == NULL || ctx->esp_uart == NULL)
    {
        return SP_ERR;
    }

    n = snprintf(tx, sizeof(tx), "REQ_OTP:%s\r\n", uid);
    if (n <= 0 || n >= (int)sizeof(tx))
    {
        return SP_ERR;
    }

    uart_flush(ctx->esp_uart);
    if (HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)tx, (uint16_t)n, 1000U) != HAL_OK)
    {
        return SP_ERR;
    }

    if (uart_read_token(ctx->esp_uart, ack, (uint16_t)sizeof(ack), 12000U) != HAL_OK)
    {
        return SP_TIMEOUT;
    }

    sp_log(ctx, "[STM32] ACK Received: %s\r\n", ack);
    if (strstr(ack, "ACK:OTP_SENT") != NULL)
    {
        return SP_OK;
    }
    return SP_DENIED;
}

static sp_status_t auth_uid_pin_only(sp_ctx_t *ctx, const char *uid, const char *pin)
{
    char tx[96];
    char ack[128];
    int n;
    const char *formats[2] = {
        "AUTH_UID_PIN:%s:%s\r\n",
        "UIDPIN:%s:%s\r\n"
    };
    uint8_t i;

    if (ctx == NULL || uid == NULL || pin == NULL || ctx->esp_uart == NULL)
    {
        return SP_ERR;
    }

    for (i = 0U; i < 2U; i++)
    {
        n = snprintf(tx, sizeof(tx), formats[i], uid, pin);
        if (n <= 0 || n >= (int)sizeof(tx))
        {
            return SP_ERR;
        }

        sp_log(ctx, "[STM32] TX->ESP32: %s", tx);
        uart_flush(ctx->esp_uart);
        if (HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)tx, (uint16_t)n, 1200U) != HAL_OK)
        {
            return SP_ERR;
        }

        if (uart_read_token(ctx->esp_uart, ack, (uint16_t)sizeof(ack), 6000U) == HAL_OK)
        {
            sp_log(ctx, "[STM32] ACK Received: %s\r\n", ack);
            if (strstr(ack, "ACK:ACCESS_GRANTED") != NULL)
            {
                return SP_OK;
            }
            return SP_DENIED;
        }
        /* Only retry legacy UIDPIN format if no response arrived (timeout). */
    }

    sp_log(ctx, "[STM32] UID+PIN auth timeout\r\n");
    return SP_TIMEOUT;
}

#if SP_FLOW_MODE == SP_FLOW_STEP_OTP_ONLY
static sp_status_t verify_otp_only(sp_ctx_t *ctx, const char *uid, const char *otp)
{
    char tx[96];
    char ack[128];
    int n;

    if (ctx == NULL || uid == NULL || otp == NULL || ctx->esp_uart == NULL)
    {
        return SP_ERR;
    }

    n = snprintf(tx, sizeof(tx), "OTP:%s:%s\r\n", uid, otp);
    if (n <= 0 || n >= (int)sizeof(tx))
    {
        return SP_ERR;
    }

    sp_log(ctx, "[STM32] TX->ESP32: %s", tx);
    uart_flush(ctx->esp_uart);
    if (HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)tx, (uint16_t)n, 1200U) != HAL_OK)
    {
        return SP_ERR;
    }

    if (uart_read_token(ctx->esp_uart, ack, (uint16_t)sizeof(ack), 12000U) != HAL_OK)
    {
        sp_log(ctx, "[STM32] OTP verify timeout\r\n");
        return SP_TIMEOUT;
    }

    sp_log(ctx, "[STM32] ACK Received: %s\r\n", ack);
    if (strstr(ack, "ACK:ACCESS_GRANTED") != NULL)
    {
        return SP_OK;
    }
    return SP_DENIED;
}
#endif

static sp_status_t verify_secure_payload(sp_ctx_t *ctx, const char *frame)
{
    char ack[128];
    size_t tx_len;

    if (ctx == NULL || frame == NULL || ctx->esp_uart == NULL)
    {
        return SP_ERR;
    }

    tx_len = strlen(frame);
    uart_flush(ctx->esp_uart);
    if (HAL_UART_Transmit(ctx->esp_uart, (uint8_t *)frame, (uint16_t)tx_len, 1200U) != HAL_OK)
    {
        return SP_ERR;
    }

    if (uart_read_token(ctx->esp_uart, ack, (uint16_t)sizeof(ack), 12000U) != HAL_OK)
    {
        return SP_TIMEOUT;
    }

    sp_log(ctx, "[STM32] ACK Received: %s\r\n", ack);
    if (strstr(ack, "ACK:ACCESS_GRANTED") != NULL)
    {
        return SP_OK;
    }
    return SP_DENIED;
}

static sp_status_t process_one_card(sp_ctx_t *ctx)
{
    char uid[SP_UID_MAX_HEX_LEN + 1U];
    char uid_line[32];
    char pin[SP_PIN_MAX_LEN + 1U];
    char otp[SP_OTP_LEN + 1U];
    char verify_frame[2U + (SP_AES_IV_LEN * 2U) + 1U + (SP_AES_MAX_CIPHER_LEN * 2U) + 16U];
    sp_status_t st;

    if (ctx == NULL)
    {
        return SP_ERR;
    }

    if (read_uid_hex_from_rc522(uid, (uint16_t)sizeof(uid)) != HAL_OK)
    {
        return SP_ERR;
    }

    sp_log(ctx, "[STM32] UID Read: %s\r\n", uid);
    sp_log(ctx, "UID:%s\r\n", uid);
    send_uid_scan(ctx, uid);
    (void)snprintf(uid_line, sizeof(uid_line), "UID:%s", uid);
    sp_ui(ctx, 6U, uid_line);

#if SP_FLOW_MODE == SP_FLOW_STEP_UID_PIN
    sp_ui(ctx, 7U, "Enter PIN");
    sp_log(ctx, "Enter PIN then press Enter:\r\n");
    if (read_pin_with_progress(ctx,
                               uid,
                               pin,
                               (uint16_t)sizeof(pin),
                               60000U,
                               2U,
                               SP_PIN_MAX_LEN) != HAL_OK)
    {
        sp_log(ctx, "[STM32] PIN timeout\r\n");
        return SP_TIMEOUT;
    }
    sp_log(ctx, "[STM32] PIN Entered\r\n");

    sp_ui(ctx, 8U, "Checking UID+PIN");
    st = auth_uid_pin_only(ctx, uid, pin);
    if (st == SP_OK)
    {
        sp_ui(ctx, 8U, "UID+PIN OK");
    }
    else
    {
        sp_ui(ctx, 8U, "UID+PIN FAILED");
    }
    return st;

#elif SP_FLOW_MODE == SP_FLOW_STEP_OTP_ONLY
    uint32_t otp_window_start = 0U;
    uint32_t elapsed = 0U;
    uint32_t remaining_ms = 0U;
    uint32_t input_timeout = 0U;

    sp_ui(ctx, 8U, "Requesting OTP");
    sp_log(ctx, "[STM32] Requesting OTP for UID:%s\r\n", uid);
    st = request_otp(ctx, uid);
    if (st == SP_OK)
    {
        sp_ui(ctx, 8U, "OTP Sent");
    }
    else
    {
        sp_ui(ctx, 8U, "OTP request failed");
        return st;
    }

    otp_window_start = HAL_GetTick();
    while (1)
    {
        elapsed = HAL_GetTick() - otp_window_start;
        if (elapsed >= SP_OTP_RETRY_WINDOW_MS)
        {
            sp_ui(ctx, 9U, "OTP expired");
            sp_log(ctx, "[STM32] OTP window expired\r\n");
            return SP_TIMEOUT;
        }

        remaining_ms = SP_OTP_RETRY_WINDOW_MS - elapsed;
        input_timeout = (remaining_ms > 60000U) ? 60000U : remaining_ms;

        sp_ui(ctx, 9U, "Enter OTP");
        sp_log(ctx, "Enter 6-digit OTP then press Enter:\r\n");
        if (read_otp_with_progress(ctx,
                                   uid,
                                   otp,
                                   (uint16_t)sizeof(otp),
                                   input_timeout,
                                   SP_OTP_LEN,
                                   SP_OTP_LEN) != HAL_OK)
        {
            continue;
        }
        sp_log(ctx, "[STM32] OTP Entered\r\n");

        st = verify_otp_only(ctx, uid, otp);
        if (st == SP_OK)
        {
            return SP_OK;
        }
        if (st == SP_DENIED)
        {
            uint32_t rem_sec = (SP_OTP_RETRY_WINDOW_MS - (HAL_GetTick() - otp_window_start)) / 1000U;
            sp_ui(ctx, 9U, "Wrong OTP - retry");
            sp_log(ctx, "[STM32] Wrong OTP, retry allowed (%lus left)\r\n", (unsigned long)rem_sec);
            continue;
        }
        return st;
    }

#else
    uint32_t otp_window_start = 0U;
    uint32_t elapsed = 0U;
    uint32_t remaining_ms = 0U;
    uint32_t input_timeout = 0U;

    sp_ui(ctx, 7U, "Enter PIN");
    sp_log(ctx, "Enter PIN then press Enter:\r\n");
    if (read_pin_with_progress(ctx,
                               uid,
                               pin,
                               (uint16_t)sizeof(pin),
                               60000U,
                               2U,
                               SP_PIN_MAX_LEN) != HAL_OK)
    {
        sp_log(ctx, "[STM32] PIN timeout\r\n");
        return SP_TIMEOUT;
    }
    sp_log(ctx, "[STM32] PIN Entered\r\n");

    sp_ui(ctx, 8U, "Verifying PIN");
    st = auth_uid_pin_only(ctx, uid, pin);
    if (st != SP_OK)
    {
        sp_ui(ctx, 8U, (st == SP_DENIED) ? "Wrong PIN" : "PIN Check Failed");
        sp_log(ctx, "[STM32] PIN verification failed (%d); OTP not requested\r\n", (int)st);
        return st;
    }
    sp_ui(ctx, 8U, "PIN OK - Requesting OTP");
    sp_log(ctx, "[STM32] Requesting OTP for UID:%s\r\n", uid);
    st = request_otp(ctx, uid);
    if (st == SP_OK)
    {
        sp_ui(ctx, 8U, "OTP Sent");
    }
    else
    {
        sp_ui(ctx, 8U, "OTP request failed");
        return st;
    }

    otp_window_start = HAL_GetTick();
    while (1)
    {
        elapsed = HAL_GetTick() - otp_window_start;
        if (elapsed >= SP_OTP_RETRY_WINDOW_MS)
        {
            sp_ui(ctx, 9U, "OTP expired");
            sp_log(ctx, "[STM32] OTP window expired\r\n");
            return SP_TIMEOUT;
        }

        remaining_ms = SP_OTP_RETRY_WINDOW_MS - elapsed;
        input_timeout = (remaining_ms > 60000U) ? 60000U : remaining_ms;

        sp_ui(ctx, 9U, "Enter OTP");
        sp_log(ctx, "Enter 6-digit OTP then press Enter:\r\n");
        if (read_otp_with_progress(ctx,
                                   uid,
                                   otp,
                                   (uint16_t)sizeof(otp),
                                   input_timeout,
                                   SP_OTP_LEN,
                                   SP_OTP_LEN) != HAL_OK)
        {
            continue;
        }
        sp_log(ctx, "[STM32] OTP Entered\r\n");
        sp_log(ctx, "[STM32] Nonce Generated\r\n");
        sp_log(ctx, "[STM32] SHA256 Computed\r\n");

        if (build_verify_frame(uid, pin, otp, verify_frame, (uint16_t)sizeof(verify_frame)) != HAL_OK)
        {
            sp_log(ctx, "[STM32] AES payload build failed\r\n");
            return SP_ERR;
        }
        sp_log(ctx, "[STM32] AES Encryption Done\r\n");
        sp_log(ctx, "[STM32] Payload Sent\r\n");

        st = verify_secure_payload(ctx, verify_frame);
        if (st == SP_OK)
        {
            return SP_OK;
        }
        if (st == SP_DENIED)
        {
            uint32_t rem_sec = (SP_OTP_RETRY_WINDOW_MS - (HAL_GetTick() - otp_window_start)) / 1000U;
            sp_ui(ctx, 9U, "Wrong OTP - retry");
            sp_log(ctx, "[STM32] Wrong OTP, retry allowed (%lus left)\r\n", (unsigned long)rem_sec);
            continue;
        }
        return st;
    }
#endif
}

void SP_Init(sp_ctx_t *ctx)
{
    if (ctx == NULL)
    {
        return;
    }
    sp_led_off(ctx);
    if (sp_hw_rng_init() != HAL_OK)
    {
        sp_log(ctx, "[STM32] WARNING: Hardware RNG init failed\r\n");
    }
    sp_ui(ctx, 0U, "Secure Medical Passport");
    sp_ui(ctx, 1U, "Scan Card");
}

void SP_RunLoop(sp_ctx_t *ctx)
{
    static uint8_t card_latched = 0U;
    sp_status_t st;

    if (ctx == NULL)
    {
        return;
    }

    if (MFRC522_IsCardPresent() == 0U)
    {
        if (card_latched != 0U)
        {
            card_latched = 0U;
            sp_ui(ctx, 1U, "Scan Card");
            sp_led_off(ctx);
        }
        HAL_Delay(50U);
        return;
    }

    if (card_latched != 0U)
    {
        HAL_Delay(80U);
        return;
    }
    card_latched = 1U;

    st = process_one_card(ctx);
    if (st == SP_OK)
    {
        sp_ui(ctx, 10U, "Access Granted");
        sp_led_ok(ctx);
    }
    else
    {
        sp_ui(ctx, 10U, "Access Denied");
        sp_led_err(ctx);
    }
    HAL_Delay(600U);
}
