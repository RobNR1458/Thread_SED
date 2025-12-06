/*
 * Power Management Configuration for Thread SED
 *
 * This module configures ESP32-C6 power management for optimal battery life:
 * - Maximum CPU frequency: 80 MHz (minimum safe for flash & peripherals)
 * - Minimum CPU frequency: 80 MHz (constant, no frequency scaling)
 * - Light sleep: Enabled (automatic entry during idle)
 *
 * Note: 40 MHz is NOT supported for ESP32-C6 with active peripherals due to:
 *   - Flash controller requires APB ≥ 80 MHz
 *   - IEEE 802.15.4 radio timing requirements
 *   - Peripheral bus (I2C, UART, etc.) stability
 *
 * Power impact: 80 MHz vs 40 MHz difference is minimal (~0.2 mA) because
 * CPU is only active ~1% of time (most time in deep sleep at 2-3 mA).
 */

#include "esp_pm.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "power_config";

esp_err_t configure_power_management(void)
{
    // Power management configuration for ESP32-C6
    // Minimum safe frequency: 80 MHz (required for flash, peripherals, radio)
    esp_pm_config_t pm_config = {
        .max_freq_mhz = 80,  // Minimum safe frequency for ESP32-C6
        .min_freq_mhz = 80,  // Keep constant (no DFS) for stability
#if CONFIG_FREERTOS_USE_TICKLESS_IDLE
        .light_sleep_enable = true  // Enable automatic light sleep
#else
        .light_sleep_enable = false
#endif
    };

    esp_err_t ret = esp_pm_configure(&pm_config);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure power management: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Power management configured:");
    ESP_LOGI(TAG, "  - CPU frequency: %d MHz (minimum safe for ESP32-C6)", pm_config.max_freq_mhz);
    ESP_LOGI(TAG, "  - Light sleep: %s", pm_config.light_sleep_enable ? "ENABLED" : "DISABLED");
    ESP_LOGI(TAG, "  - Dynamic Frequency Scaling: DISABLED (constant frequency)");

    return ESP_OK;
}
