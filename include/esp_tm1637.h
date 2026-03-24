#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef ESP_COMPONENT_INIT_FLAGS_DEFINED
#define ESP_COMPONENT_INIT_FLAGS_DEFINED
typedef enum {
    ESP_INIT_NONE = 0,
    ESP_INIT_AT = (1U << 0),
    ESP_INIT_LOG = (1U << 1),
} esp_component_init_flags_t;
#endif

#define ESP_TM1637_DIGITS 4U

/**
 * @brief Runtime configuration for one TM1637 display.
 */
typedef struct {
    int clk_gpio_num;
    int dio_gpio_num;
    uint8_t brightness;
    bool display_on;
} esp_tm1637_config_t;

/**
 * @brief Initialize the TM1637 component.
 *
 * @param flags Bitwise OR of @ref esp_component_init_flags_t values.
 * @return ESP_OK on success or an error code on failure.
 */
esp_err_t esp_tm1637_init_flags(uint32_t flags);

#define ESP_TM1637_INIT_SELECT(_1, _2, NAME, ...) NAME
#define ESP_TM1637_INIT_ONE(flags) esp_tm1637_init_flags((uint32_t)(flags))
#define ESP_TM1637_INIT_TWO(flag_a, flag_b) esp_tm1637_init_flags((uint32_t)(flag_a) | (uint32_t)(flag_b))
#define esp_tm1637_init(...) \
    ESP_TM1637_INIT_SELECT(__VA_ARGS__, ESP_TM1637_INIT_TWO, ESP_TM1637_INIT_ONE)(__VA_ARGS__)

/**
 * @brief Deinitialize the TM1637 component and release all owned resources.
 */
esp_err_t esp_tm1637_deinit(void);

/**
 * @brief Report whether the TM1637 component is initialized.
 */
bool esp_tm1637_is_initialized(void);

/**
 * @brief Report whether the TM1637 display has been configured with pins.
 */
bool esp_tm1637_is_configured(void);

/**
 * @brief Get the current TM1637 configuration.
 *
 * @param out_config Destination for the current configuration.
 */
esp_err_t esp_tm1637_get_config(esp_tm1637_config_t *out_config);

/**
 * @brief Configure the TM1637 display pins and default display state.
 *
 * @param config Display configuration.
 */
esp_err_t esp_tm1637_configure(const esp_tm1637_config_t *config);

/**
 * @brief Clear all four digits.
 */
esp_err_t esp_tm1637_clear(void);

/**
 * @brief Set display brightness and on/off state.
 *
 * @param brightness Brightness level in the range 0..7.
 * @param display_on True to enable the display, false to blank it.
 */
esp_err_t esp_tm1637_set_brightness(uint8_t brightness, bool display_on);

/**
 * @brief Write raw segment bytes to the display.
 *
 * @param segments Segment bytes to write.
 * @param count Number of bytes to write, 1..4.
 * @param position Starting digit position, 0..3.
 */
esp_err_t esp_tm1637_set_segments(const uint8_t *segments, size_t count, uint8_t position);

/**
 * @brief Render up to four characters as TM1637 text.
 *
 * A dot character (`.`) applies to the previous digit when possible.
 *
 * @param text ASCII text to render.
 */
esp_err_t esp_tm1637_set_text(const char *text);

/**
 * @brief Render one signed integer on the display.
 *
 * Values outside the four-digit display range are clamped to `----`.
 *
 * @param value Signed integer to render.
 */
esp_err_t esp_tm1637_set_int(int value);

#ifdef __cplusplus
}
#endif
