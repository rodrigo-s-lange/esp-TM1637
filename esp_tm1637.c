#include <ctype.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "esp_at.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_pins.h"
#include "esp_tm1637.h"

static const char *TAG = "esp_tm1637";

#define TM1637_DATA_AUTO      0x40U
#define TM1637_ADDR_BASE      0xC0U
#define TM1637_CTRL_BASE      0x88U
#define TM1637_DELAY_US       5U
#define TM1637_AT_TEXT_MAX    16U

static bool s_initialized = false;
static bool s_log_enabled = false;
static bool s_at_enabled = false;
static bool s_configured = false;
static bool s_release_handler_registered = false;
static StaticSemaphore_t s_mutex_buffer;
static SemaphoreHandle_t s_mutex = NULL;
static esp_tm1637_config_t s_config = {0};
static uint8_t s_segments[ESP_TM1637_DIGITS] = {0};

#define TM1637_LOGI(...) do { if (s_log_enabled) ESP_LOGI(TAG, __VA_ARGS__); } while (0)
#define TM1637_LOGW(...) do { if (s_log_enabled) ESP_LOGW(TAG, __VA_ARGS__); } while (0)

static esp_err_t register_at_commands(void);
static void unregister_at_commands(void);
static void handle_at_tm1637_query(const char *param);
static void handle_at_tm1637(const char *param);

/**
 * @brief Lock the component mutex.
 */
static bool lock_component(TickType_t ticks_to_wait)
{
    return (s_mutex != NULL) && (xSemaphoreTake(s_mutex, ticks_to_wait) == pdTRUE);
}

/**
 * @brief Unlock the component mutex.
 */
static void unlock_component(void)
{
    if (s_mutex != NULL) {
        xSemaphoreGive(s_mutex);
    }
}

/**
 * @brief Trim leading and trailing ASCII whitespace in-place.
 */
static char *trim_ws(char *s)
{
    if (s == NULL) return NULL;
    while (*s != '\0' && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) {
        s[n - 1] = '\0';
        n--;
    }
    return s;
}

/**
 * @brief Compare two strings case-insensitively.
 */
static bool ci_equals(const char *a, const char *b)
{
    if (a == NULL || b == NULL) return false;
    while (*a != '\0' && *b != '\0') {
        if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

/**
 * @brief Parse an unsigned integer token that may be decimal or `0x`-prefixed.
 */
static bool parse_u32(const char *text, uint32_t *out_value)
{
    if (text == NULL || out_value == NULL) return false;
    char *end = NULL;
    unsigned long value = strtoul(text, &end, 0);
    if (end == text || *end != '\0' || value > UINT32_MAX) return false;
    *out_value = (uint32_t)value;
    return true;
}

/**
 * @brief Parse a display brightness token in the range 0..7.
 */
static bool parse_brightness(const char *text, uint8_t *out_value)
{
    uint32_t value = 0;
    if (!parse_u32(text, &value) || value > 7U) return false;
    *out_value = (uint8_t)value;
    return true;
}

/**
 * @brief Parse an ON/OFF token.
 */
static bool parse_on_off(const char *text, bool *out_on)
{
    if (text == NULL || out_on == NULL) return false;
    if (ci_equals(text, "ON")) {
        *out_on = true;
        return true;
    }
    if (ci_equals(text, "OFF")) {
        *out_on = false;
        return true;
    }
    return false;
}

/**
 * @brief Translate TM1637 configuration and ownership errors into user-facing text.
 */
static const char *describe_tm1637_error(esp_err_t err)
{
    switch (err) {
        case ESP_OK:
            return "OK";
        case ESP_ERR_INVALID_ARG:
            return "invalid parameter";
        case ESP_ERR_INVALID_STATE:
            return "display not initialized or not configured";
        case ESP_ERR_TIMEOUT:
            return "display bus timed out";
        case ESP_ERR_NO_MEM:
            return "internal resource allocation failed";
        default:
            return esp_err_to_name(err);
    }
}

/**
 * @brief Set one GPIO line high or low on the open-drain TM1637 bus.
 */
static inline void tm1637_line_write(int gpio_num, int level)
{
    gpio_set_level((gpio_num_t)gpio_num, level ? 1 : 0);
    esp_rom_delay_us(TM1637_DELAY_US);
}

/**
 * @brief Drive the TM1637 DIO line high or low.
 */
static inline void tm1637_dio(int level)
{
    tm1637_line_write(s_config.dio_gpio_num, level);
}

/**
 * @brief Drive the TM1637 CLK line high or low.
 */
static inline void tm1637_clk(int level)
{
    tm1637_line_write(s_config.clk_gpio_num, level);
}

/**
 * @brief Generate a TM1637 start condition.
 */
static void tm1637_start(void)
{
    tm1637_dio(1);
    tm1637_clk(1);
    tm1637_dio(0);
    tm1637_clk(0);
}

/**
 * @brief Generate a TM1637 stop condition.
 */
static void tm1637_stop(void)
{
    tm1637_clk(0);
    tm1637_dio(0);
    tm1637_clk(1);
    tm1637_dio(1);
}

/**
 * @brief Write one byte to the TM1637 bus and consume the acknowledge bit.
 */
static esp_err_t tm1637_write_byte(uint8_t value)
{
    for (int i = 0; i < 8; i++) {
        tm1637_clk(0);
        tm1637_dio((value >> i) & 0x01U);
        tm1637_clk(1);
    }

    tm1637_clk(0);
    tm1637_dio(1);
    tm1637_clk(1);
    (void)gpio_get_level((gpio_num_t)s_config.dio_gpio_num);
    tm1637_clk(0);
    return ESP_OK;
}

/**
 * @brief Push the display control command with current brightness and on/off state.
 */
static esp_err_t tm1637_update_control_locked(void)
{
    tm1637_start();
    esp_err_t err = tm1637_write_byte(TM1637_CTRL_BASE |
                                      (s_config.display_on ? 0x08U : 0x00U) |
                                      (s_config.brightness & 0x07U));
    tm1637_stop();
    return err;
}

/**
 * @brief Push the cached segment buffer to the display.
 */
static esp_err_t tm1637_flush_locked(void)
{
    tm1637_start();
    esp_err_t err = tm1637_write_byte(TM1637_DATA_AUTO);
    tm1637_stop();
    if (err != ESP_OK) return err;

    tm1637_start();
    err = tm1637_write_byte(TM1637_ADDR_BASE);
    if (err == ESP_OK) {
        for (size_t i = 0; i < ESP_TM1637_DIGITS; i++) {
            err = tm1637_write_byte(s_segments[i]);
            if (err != ESP_OK) break;
        }
    }
    tm1637_stop();
    if (err != ESP_OK) return err;

    return tm1637_update_control_locked();
}

/**
 * @brief Clear TM1637 ownership from `esp_pins`.
 */
static void release_pins(void)
{
    if (!esp_pins_is_initialized()) return;
    if (s_config.clk_gpio_num >= 0) {
        (void)esp_pins_release_owner((uint8_t)s_config.clk_gpio_num, ESP_PINS_OWNER_TM1637);
    }
    if (s_config.dio_gpio_num >= 0 && s_config.dio_gpio_num != s_config.clk_gpio_num) {
        (void)esp_pins_release_owner((uint8_t)s_config.dio_gpio_num, ESP_PINS_OWNER_TM1637);
    }
}

/**
 * @brief Claim TM1637 pins in `esp_pins` for diagnostics and conflict tracking.
 */
static esp_err_t claim_pins(const esp_tm1637_config_t *config)
{
    if (!esp_pins_is_initialized()) return ESP_OK;

    esp_err_t err = esp_pins_claim_owner_ex((uint8_t)config->clk_gpio_num, ESP_PINS_OWNER_TM1637, "TM1637 CLK");
    if (err != ESP_OK) return err;

    err = esp_pins_claim_owner_ex((uint8_t)config->dio_gpio_num, ESP_PINS_OWNER_TM1637, "TM1637 DIO");
    if (err != ESP_OK) {
        (void)esp_pins_release_owner((uint8_t)config->clk_gpio_num, ESP_PINS_OWNER_TM1637);
        return err;
    }
    return ESP_OK;
}

/**
 * @brief Reset the configured GPIOs and component state.
 */
static void release_display_locked(void)
{
    if (s_configured) {
        gpio_reset_pin((gpio_num_t)s_config.clk_gpio_num);
        gpio_reset_pin((gpio_num_t)s_config.dio_gpio_num);
    }
    release_pins();
    memset(s_segments, 0, sizeof(s_segments));
    s_config = (esp_tm1637_config_t){0};
    s_configured = false;
}

/**
 * @brief Release callback invoked by `esp_pins` when another owner preempts TM1637 pins.
 */
static esp_err_t tm1637_owner_release_by_pin(uint8_t pin)
{
    if (!s_configured) return ESP_OK;
    if (pin != (uint8_t)s_config.clk_gpio_num && pin != (uint8_t)s_config.dio_gpio_num) return ESP_ERR_INVALID_ARG;
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;
    TM1637_LOGW("releasing display because gpio %u was requested by another owner", (unsigned)pin);
    release_display_locked();
    unlock_component();
    return ESP_OK;
}

/**
 * @brief Register the TM1637 release callback with `esp_pins` once.
 */
static esp_err_t ensure_release_handler(void)
{
    if (!esp_pins_is_initialized()) return ESP_OK;
    if (s_release_handler_registered) return ESP_OK;

    esp_err_t err = esp_pins_set_owner_release_handler(ESP_PINS_OWNER_TM1637, tm1637_owner_release_by_pin);
    if (err == ESP_OK) {
        s_release_handler_registered = true;
    }
    return err;
}

/**
 * @brief Remove the TM1637 release callback from `esp_pins`.
 */
static void clear_release_handler(void)
{
    if (!s_release_handler_registered) return;
    if (esp_pins_is_initialized()) {
        (void)esp_pins_set_owner_release_handler(ESP_PINS_OWNER_TM1637, NULL);
    }
    s_release_handler_registered = false;
}

/**
 * @brief Encode one ASCII character into a 7-segment TM1637 byte.
 */
static uint8_t encode_char(char c)
{
    switch ((char)toupper((unsigned char)c)) {
        case '0': return 0x3F;
        case '1': return 0x06;
        case '2': return 0x5B;
        case '3': return 0x4F;
        case '4': return 0x66;
        case '5': return 0x6D;
        case '6': return 0x7D;
        case '7': return 0x07;
        case '8': return 0x7F;
        case '9': return 0x6F;
        case 'A': return 0x77;
        case 'B': return 0x7C;
        case 'C': return 0x39;
        case 'D': return 0x5E;
        case 'E': return 0x79;
        case 'F': return 0x71;
        case 'G': return 0x3D;
        case 'H': return 0x76;
        case 'I': return 0x30;
        case 'J': return 0x1E;
        case 'L': return 0x38;
        case 'N': return 0x54;
        case 'O': return 0x3F;
        case 'P': return 0x73;
        case 'R': return 0x50;
        case 'S': return 0x6D;
        case 'T': return 0x78;
        case 'U': return 0x3E;
        case '-': return 0x40;
        case '_': return 0x08;
        case ' ': return 0x00;
        default:  return 0x00;
    }
}

esp_err_t esp_tm1637_init_flags(uint32_t flags)
{
    bool log_enabled = (flags & ESP_INIT_LOG) != 0U;
    bool at_enabled = (flags & ESP_INIT_AT) != 0U;

    if (s_initialized) return ESP_ERR_INVALID_STATE;
    if (at_enabled && !esp_at_is_initialized()) return ESP_ERR_INVALID_STATE;

    s_mutex = xSemaphoreCreateMutexStatic(&s_mutex_buffer);
    if (s_mutex == NULL) return ESP_ERR_NO_MEM;

    s_log_enabled = log_enabled;
    s_at_enabled = at_enabled;

    esp_err_t err = ensure_release_handler();
    if (err != ESP_OK) {
        s_mutex = NULL;
        s_log_enabled = false;
        s_at_enabled = false;
        return err;
    }

    if (s_at_enabled) {
        err = register_at_commands();
        if (err != ESP_OK) {
            clear_release_handler();
            s_mutex = NULL;
            s_log_enabled = false;
            s_at_enabled = false;
            return err;
        }
    }

    s_initialized = true;
    TM1637_LOGI("initialized (AT=%s)", s_at_enabled ? "on" : "off");
    return ESP_OK;
}

esp_err_t esp_tm1637_deinit(void)
{
    if (!s_initialized) return ESP_ERR_INVALID_STATE;
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;

    unregister_at_commands();
    release_display_locked();
    clear_release_handler();

    s_initialized = false;
    s_log_enabled = false;
    s_at_enabled = false;

    unlock_component();
    s_mutex = NULL;
    return ESP_OK;
}

bool esp_tm1637_is_initialized(void)
{
    return s_initialized;
}

bool esp_tm1637_is_configured(void)
{
    return s_initialized && s_configured;
}

esp_err_t esp_tm1637_get_config(esp_tm1637_config_t *out_config)
{
    if (out_config == NULL) return ESP_ERR_INVALID_ARG;
    if (!esp_tm1637_is_configured()) return ESP_ERR_INVALID_STATE;
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;
    *out_config = s_config;
    unlock_component();
    return ESP_OK;
}

esp_err_t esp_tm1637_configure(const esp_tm1637_config_t *config)
{
    if (!s_initialized || config == NULL) return ESP_ERR_INVALID_STATE;
    if (config->clk_gpio_num < 0 || config->dio_gpio_num < 0 ||
        config->clk_gpio_num == config->dio_gpio_num || config->brightness > 7U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;

    esp_err_t err = ensure_release_handler();
    if (err != ESP_OK) {
        unlock_component();
        return err;
    }

    release_display_locked();

    err = claim_pins(config);
    if (err != ESP_OK) {
        unlock_component();
        return err;
    }

    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << (uint32_t)config->clk_gpio_num) | (1ULL << (uint32_t)config->dio_gpio_num),
        .mode = GPIO_MODE_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        release_pins();
        unlock_component();
        return err;
    }

    s_config = *config;
    memset(s_segments, 0, sizeof(s_segments));
    s_configured = true;
    tm1637_clk(1);
    tm1637_dio(1);
    err = tm1637_flush_locked();
    unlock_component();
    return err;
}

esp_err_t esp_tm1637_clear(void)
{
    if (!esp_tm1637_is_configured()) return ESP_ERR_INVALID_STATE;
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;
    memset(s_segments, 0, sizeof(s_segments));
    esp_err_t err = tm1637_flush_locked();
    unlock_component();
    return err;
}

esp_err_t esp_tm1637_set_brightness(uint8_t brightness, bool display_on)
{
    if (!esp_tm1637_is_configured()) return ESP_ERR_INVALID_STATE;
    if (brightness > 7U) return ESP_ERR_INVALID_ARG;
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;
    s_config.brightness = brightness;
    s_config.display_on = display_on;
    esp_err_t err = tm1637_update_control_locked();
    unlock_component();
    return err;
}

esp_err_t esp_tm1637_set_segments(const uint8_t *segments, size_t count, uint8_t position)
{
    if (!esp_tm1637_is_configured()) return ESP_ERR_INVALID_STATE;
    if (segments == NULL || count == 0U || count > ESP_TM1637_DIGITS || position >= ESP_TM1637_DIGITS ||
        ((size_t)position + count) > ESP_TM1637_DIGITS) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!lock_component(pdMS_TO_TICKS(50))) return ESP_ERR_TIMEOUT;
    memcpy(&s_segments[position], segments, count);
    esp_err_t err = tm1637_flush_locked();
    unlock_component();
    return err;
}

esp_err_t esp_tm1637_set_text(const char *text)
{
    if (!esp_tm1637_is_configured()) return ESP_ERR_INVALID_STATE;
    if (text == NULL) return ESP_ERR_INVALID_ARG;

    uint8_t encoded[ESP_TM1637_DIGITS] = {0};
    size_t out = 0U;
    for (size_t i = 0; text[i] != '\0' && out < ESP_TM1637_DIGITS; i++) {
        if (text[i] == '.') {
            if (out > 0U) {
                encoded[out - 1U] |= 0x80U;
            }
            continue;
        }
        encoded[out++] = encode_char(text[i]);
    }

    return esp_tm1637_set_segments(encoded, ESP_TM1637_DIGITS, 0U);
}

esp_err_t esp_tm1637_set_int(int value)
{
    if (!esp_tm1637_is_configured()) return ESP_ERR_INVALID_STATE;

    char text[ESP_TM1637_DIGITS + 1U] = {0};
    if (value > 9999 || value < -999) {
        strcpy(text, "----");
    } else {
        snprintf(text, sizeof(text), "%4d", value);
    }
    return esp_tm1637_set_text(text);
}

static esp_err_t register_at_commands(void)
{
    esp_err_t err = esp_at_register_cmd_example("AT+TM1637?", handle_at_tm1637_query, "AT+TM1637?");
    if (err != ESP_OK) return err;

    err = esp_at_register_cmd_example("AT+TM1637", handle_at_tm1637, "AT+TM1637=CFG,4,5,7,ON");
    if (err != ESP_OK) {
        (void)esp_at_unregister_cmd("AT+TM1637?");
        return err;
    }

    err = esp_at_set_help_visible("AT+TM1637", false);
    if (err != ESP_OK) {
        (void)esp_at_unregister_cmd("AT+TM1637");
        (void)esp_at_unregister_cmd("AT+TM1637?");
        return err;
    }
    return ESP_OK;
}

static void unregister_at_commands(void)
{
    (void)esp_at_unregister_cmd("AT+TM1637?");
    (void)esp_at_unregister_cmd("AT+TM1637");
}

static void handle_at_tm1637_query(const char *param)
{
    (void)param;
    AT(C "TM1637:");
    AT(C "  State      : %s", s_initialized ? G "initialized" W : R "not initialized" W);
    AT(C "  Display    : %s", s_configured ? G "configured" W : Y "not configured" W);
    if (s_configured) {
        AT(C "  CLK/DIO    : %d / %d", s_config.clk_gpio_num, s_config.dio_gpio_num);
        AT(C "  Brightness : %u", (unsigned)s_config.brightness);
        AT(C "  Power      : %s", s_config.display_on ? "on" : "off");
    }
    AT(C "Usage:");
    AT(C "  AT+TM1637=CFG,<clk>,<dio>[,<brightness>[,ON|OFF]]");
    AT(C "  AT+TM1637=TEXT,<text>");
    AT(C "  AT+TM1637=INT,<value>");
    AT(C "  AT+TM1637=RAW,<b0>,<b1>,<b2>,<b3>");
    AT(C "  AT+TM1637=BRIGHT,<0..7>[,ON|OFF]");
    AT(C "  AT+TM1637=CLEAR");
}

static void handle_at_tm1637(const char *param)
{
    if (param == NULL || *param == '\0') {
        AT(R "ERROR: use AT+TM1637? for syntax");
        return;
    }

    char work[128];
    if (strlen(param) >= sizeof(work)) {
        AT(R "ERROR: command too long");
        return;
    }
    strncpy(work, param, sizeof(work) - 1U);
    work[sizeof(work) - 1U] = '\0';

    char *tokens[8] = {0};
    int token_count = 0;
    char *ctx = NULL;
    char *tok = strtok_r(work, ",", &ctx);
    while (tok != NULL && token_count < 8) {
        tokens[token_count++] = trim_ws(tok);
        tok = strtok_r(NULL, ",", &ctx);
    }

    if (token_count == 1 && ci_equals(tokens[0], "CLEAR")) {
        esp_err_t err = esp_tm1637_clear();
        if (err != ESP_OK) {
            AT(R "ERROR: clear failed: %s", describe_tm1637_error(err));
            return;
        }
        AT(G "OK");
        return;
    }

    if (token_count >= 3 && ci_equals(tokens[0], "CFG")) {
        uint32_t clk = 0;
        uint32_t dio = 0;
        uint8_t brightness = 7U;
        bool display_on = true;
        if (!parse_u32(tokens[1], &clk) || !parse_u32(tokens[2], &dio)) {
            AT(R "ERROR: invalid pin");
            return;
        }
        if (token_count >= 4 && !parse_brightness(tokens[3], &brightness)) {
            AT(R "ERROR: invalid brightness");
            return;
        }
        if (token_count >= 5 && !parse_on_off(tokens[4], &display_on)) {
            AT(R "ERROR: invalid power state");
            return;
        }

        esp_tm1637_config_t cfg = {
            .clk_gpio_num = (int)clk,
            .dio_gpio_num = (int)dio,
            .brightness = brightness,
            .display_on = display_on,
        };
        esp_err_t err = esp_tm1637_configure(&cfg);
        if (err != ESP_OK) {
            AT(R "ERROR: cfg failed: %s", describe_tm1637_error(err));
            return;
        }
        AT(G "OK");
        return;
    }

    if (token_count == 2 && ci_equals(tokens[0], "TEXT")) {
        esp_err_t err = esp_tm1637_set_text(tokens[1]);
        if (err != ESP_OK) {
            AT(R "ERROR: text failed: %s", describe_tm1637_error(err));
            return;
        }
        AT(G "OK");
        return;
    }

    if (token_count == 2 && ci_equals(tokens[0], "INT")) {
        uint32_t raw = 0;
        if (!parse_u32(tokens[1], &raw) && !(tokens[1][0] == '-' && parse_u32(tokens[1] + 1, &raw))) {
            AT(R "ERROR: invalid value");
            return;
        }
        int value = (tokens[1][0] == '-') ? -(int)raw : (int)raw;
        esp_err_t err = esp_tm1637_set_int(value);
        if (err != ESP_OK) {
            AT(R "ERROR: int failed: %s", describe_tm1637_error(err));
            return;
        }
        AT(G "OK");
        return;
    }

    if ((token_count == 2 || token_count == 3) && ci_equals(tokens[0], "BRIGHT")) {
        uint8_t brightness = 0;
        bool display_on = true;
        if (!parse_brightness(tokens[1], &brightness)) {
            AT(R "ERROR: invalid brightness");
            return;
        }
        if (token_count == 3 && !parse_on_off(tokens[2], &display_on)) {
            AT(R "ERROR: invalid power state");
            return;
        }
        if (token_count == 2 && s_configured) {
            display_on = s_config.display_on;
        }
        esp_err_t err = esp_tm1637_set_brightness(brightness, display_on);
        if (err != ESP_OK) {
            AT(R "ERROR: brightness failed: %s", describe_tm1637_error(err));
            return;
        }
        AT(G "OK");
        return;
    }

    if (token_count == 5 && ci_equals(tokens[0], "RAW")) {
        uint8_t bytes[ESP_TM1637_DIGITS] = {0};
        for (size_t i = 0; i < ESP_TM1637_DIGITS; i++) {
            uint32_t value = 0;
            if (!parse_u32(tokens[(int)i + 1], &value) || value > 0xFFU) {
                AT(R "ERROR: invalid segment byte");
                return;
            }
            bytes[i] = (uint8_t)value;
        }
        esp_err_t err = esp_tm1637_set_segments(bytes, ESP_TM1637_DIGITS, 0U);
        if (err != ESP_OK) {
            AT(R "ERROR: raw write failed: %s", describe_tm1637_error(err));
            return;
        }
        AT(G "OK");
        return;
    }

    AT(R "ERROR: use AT+TM1637? for syntax");
}
