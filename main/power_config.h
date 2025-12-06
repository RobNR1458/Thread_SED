/*
 * Power Management Configuration Header
 */

#ifndef POWER_CONFIG_H
#define POWER_CONFIG_H

#include "esp_err.h"

/**
 * @brief Configure ESP32-C6 power management for battery optimization
 *
 * Configures power management with:
 * - 40 MHz maximum CPU frequency (low power)
 * - 40 MHz minimum CPU frequency (no frequency scaling)
 * - Automatic light sleep enabled (if CONFIG_FREERTOS_USE_TICKLESS_IDLE=y)
 *
 * @return ESP_OK on success, error code otherwise
 */
esp_err_t configure_power_management(void);

#endif // POWER_CONFIG_H
