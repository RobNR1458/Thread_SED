/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Thread Client - Sensor Data Definitions
 *
 * This header defines the sensor data structure that MUST match exactly
 * with the Thread Border Router's expected format for binary CoAP transmission.
 */

#pragma once

#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Sensor data structure - MUST match Thread_BR sensor_data_t exactly
 *
 * This structure is transmitted as binary payload over CoAP to the Border Router.
 * Total size: 52 bytes (16 + 4×4 floats)
 *
 * Layout:
 * - device_id: 16 bytes (null-terminated string)
 * - temperature: 4 bytes (float, Celsius)
 * - pressure: 4 bytes (float, hPa)
 * - humidity: 4 bytes (float, percentage)
 * - gas_concentration: 4 bytes (float, Ohms)
 */
typedef struct {
    char device_id[16];        /**< Unique device identifier (e.g., "sensor_A1B2C3") */
    float temperature;         /**< Temperature in Celsius */
    float pressure;            /**< Atmospheric pressure in hPa (hectopascals) */
    float humidity;            /**< Relative humidity in percentage (0-100%) */
    float gas_concentration;   /**< Gas resistance in Ohms (air quality indicator) */
} sensor_data_t;

/**
 * @brief Queue configuration for sensor data buffering
 *
 * Queue allows decoupling of sensor reading task from network transmission task.
 * Size of 5 items balances memory usage (5 × 52 = 260 bytes) with buffering capability.
 * This handles temporary network delays without blocking the sensor task.
 */
#define SENSOR_QUEUE_SIZE 5

/**
 * @brief Global queue handle for sensor data
 *
 * Defined in esp_ot_cli.c, initialized in app_main().
 *
 * Producer: sensor_task writes sensor_data_t every 10 seconds
 * Consumer: coap_client_task reads and transmits to Border Router
 */
extern QueueHandle_t g_sensor_queue;

#ifdef __cplusplus
}
#endif
