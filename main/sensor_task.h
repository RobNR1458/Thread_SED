/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Thread Client - BME680 Sensor Task
 */

#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Sensor task entry point
 *
 * This task performs the following operations:
 * 1. Initialize I2C bus and BME680 sensor
 * 2. Configure sensor parameters (oversampling, filter, heater profile)
 * 3. Generate unique device ID from ESP32-C6 MAC address
 * 4. Periodically read sensor data every 10 seconds
 * 5. Queue sensor data for CoAP transmission
 * 6. Handle sensor errors and recovery
 *
 * Task configuration:
 * - Priority: 4 (lower than CoAP client, medium priority)
 * - Stack size: 4096 bytes
 * - Measurement interval: 10 seconds
 *
 * Power optimization:
 * - Uses BME680 forced mode (single-shot measurement)
 * - Task blocks between measurements for power saving
 * - Sensor heater used only during gas measurement
 *
 * @param pvParameters Task parameters (unused, pass NULL)
 */
void sensor_task(void *pvParameters);

#ifdef __cplusplus
}
#endif
