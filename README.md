# esp-tm1637

`esp_tm1637` is a lightweight TM1637 4-digit display driver for this framework.

It is a device component:

- uses two GPIOs (`CLK` and `DIO`)
- integrates with `esp_pins` for ownership tracking
- integrates with `esp_runtime`
- exposes an optional AT interface for bring-up and fast testing

## Features

- `ESP_INIT_*` lifecycle
- no `malloc`
- static mutex for thread safety
- GPIO ownership and conflict tracking through `esp_pins`
- human-readable AT help and errors
- text rendering
- integer rendering
- raw segment writes
- brightness and display on/off control

## Public API

- `esp_tm1637_init(...)`
- `esp_tm1637_deinit()`
- `esp_tm1637_is_initialized()`
- `esp_tm1637_is_configured()`
- `esp_tm1637_get_config(...)`
- `esp_tm1637_configure(...)`
- `esp_tm1637_clear()`
- `esp_tm1637_set_brightness(...)`
- `esp_tm1637_set_segments(...)`
- `esp_tm1637_set_text(...)`
- `esp_tm1637_set_int(...)`

## Notes

- this component bit-bangs the TM1637 protocol directly
- `CLK` and `DIO` must be different GPIOs
- the driver expects a standard TM1637 4-digit module with external pull-ups as commonly shipped
- dots are applied to the previous digit when using `esp_tm1637_set_text()`
