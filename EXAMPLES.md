# Examples

## Direct API

```c
#include "esp_tm1637.h"

void app_main(void)
{
    ESP_ERROR_CHECK(esp_tm1637_init(ESP_INIT_NONE));

    esp_tm1637_config_t cfg = {
        .clk_gpio_num = 4,
        .dio_gpio_num = 5,
        .brightness = 7,
        .display_on = true,
    };

    ESP_ERROR_CHECK(esp_tm1637_configure(&cfg));
    ESP_ERROR_CHECK(esp_tm1637_set_text("1234"));
}
```

## Runtime-managed API

```c
#include "esp_at.h"
#include "esp_runtime.h"
#include "esp_tm1637.h"

void app_main(void)
{
    ESP_ERROR_CHECK(esp_at_init(ESP_AT_INIT_DEFAULT));
    ESP_ERROR_CHECK(esp_runtime_init(ESP_RUNTIME_AT));
    ESP_ERROR_CHECK(esp_runtime_enable(ESP_RUNTIME_MODULE_TM1637, ESP_RUNTIME_ENABLE_AT));

    esp_tm1637_config_t cfg = {
        .clk_gpio_num = 4,
        .dio_gpio_num = 5,
        .brightness = 7,
        .display_on = true,
    };

    ESP_ERROR_CHECK(esp_tm1637_configure(&cfg));
    ESP_ERROR_CHECK(esp_tm1637_set_int(123));
}
```

## AT flow

```text
AT+ESP=TM1637,ENABLE,AT
AT+TM1637=CFG,4,5,7,ON
AT+TM1637=TEXT,1234
AT+TM1637=INT,-42
AT+TM1637=BRIGHT,2
AT+TM1637=CLEAR
```
