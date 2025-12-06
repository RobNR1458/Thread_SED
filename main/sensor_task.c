/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Thread Client - BME680 Sensor Task Implementation
 */

#include <string.h>
#include "sensor_task.h"
#include "sensor_data.h"
#include "sensor_calibration.h"
#include "bme680.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"



static const char *TAG = "SENSOR_TASK";

// BME680 I2C Configuration for ESP32-C6
// Using GPIO22/23 to avoid conflicts with Thread radio on GPIO6/7
#define BME680_I2C_PORT       0
#define BME680_SDA_GPIO       GPIO_NUM_22
#define BME680_SCL_GPIO       GPIO_NUM_23
#define BME680_I2C_ADDR       BME680_I2C_ADDR_1  // 0x76 (use BME680_I2C_ADDR_1 for 0x77)

// Measurement interval (30 seconds for battery optimization)
#define SENSOR_READ_INTERVAL_MS  30000

// Sensor configuration
#define BME680_OSR_TEMP       BME680_OSR_2X   // Temperature oversampling 2x
#define BME680_OSR_PRES       BME680_OSR_4X   // Pressure oversampling 4x (best accuracy)
#define BME680_OSR_HUM        BME680_OSR_1X   // Humidity oversampling 1x (sufficient)
#define BME680_FILTER_SIZE    BME680_IIR_SIZE_3  // IIR filter size 3 (smooth fluctuations)
#define BME680_HEATER_TEMP    320             // Heater temperature 320°C (standard)
#define BME680_HEATER_DUR     150             // Heater duration 150ms
#define BME680_HEATER_PROFILE 0               // Use heater profile 0

// Retry configuration
#define SENSOR_INIT_MAX_RETRIES  3
#define SENSOR_INIT_RETRY_DELAY_MS  1000

/**
 * @brief Generate unique device ID from ESP32-C6 MAC address
 *
 * Device ID format: "sensor_XXXXXX" where XXXXXX is last 3 bytes of MAC in hex
 * Example: "sensor_A1B2C3"
 *
 * @param device_id Output buffer (must be at least 16 bytes)
 */
static void generate_device_id(char *device_id)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    snprintf(device_id, 16, "sensor_%02X%02X%02X", mac[3], mac[4], mac[5]);

    ESP_LOGI(TAG, "Generated device ID: %s", device_id);
}

/**
 * @brief Initialize BME680 sensor with retry logic
 *
 * @param dev BME680 device descriptor
 * @return ESP_OK on success, ESP_FAIL on failure after retries
 */
static esp_err_t init_bme680(bme680_t *dev)
{
    ESP_ERROR_CHECK(i2cdev_init());
    esp_err_t ret;

    // Initialize device descriptor
    ret = bme680_init_desc(dev, BME680_I2C_ADDR, BME680_I2C_PORT,
                           BME680_SDA_GPIO, BME680_SCL_GPIO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize BME680 descriptor: %s", esp_err_to_name(ret));
        return ret;
    }

    // Initialize sensor with retries
    for (int attempt = 1; attempt <= SENSOR_INIT_MAX_RETRIES; attempt++) {
        ret = bme680_init_sensor(dev);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "BME680 initialized successfully on attempt %d", attempt);
            break;
        }

        ESP_LOGW(TAG, "BME680 init failed (attempt %d/%d): %s",
                 attempt, SENSOR_INIT_MAX_RETRIES, esp_err_to_name(ret));

        if (attempt < SENSOR_INIT_MAX_RETRIES) {
            vTaskDelay(pdMS_TO_TICKS(SENSOR_INIT_RETRY_DELAY_MS));
        }
    }

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "BME680 initialization failed after %d attempts", SENSOR_INIT_MAX_RETRIES);
        bme680_free_desc(dev);
        return ESP_FAIL;
    }

    // Configure sensor parameters
    ret = bme680_set_oversampling_rates(dev, BME680_OSR_TEMP, BME680_OSR_PRES, BME680_OSR_HUM);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set oversampling rates: %s", esp_err_to_name(ret));
        bme680_free_desc(dev);
        return ret;
    }

    ret = bme680_set_filter_size(dev, BME680_FILTER_SIZE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set filter size: %s", esp_err_to_name(ret));
        bme680_free_desc(dev);
        return ret;
    }

    // Configure heater profile for gas measurement
    ret = bme680_set_heater_profile(dev, BME680_HEATER_PROFILE,
                                    BME680_HEATER_TEMP, BME680_HEATER_DUR);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set heater profile: %s", esp_err_to_name(ret));
        bme680_free_desc(dev);
        return ret;
    }

    ret = bme680_use_heater_profile(dev, BME680_HEATER_PROFILE);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to activate heater profile: %s", esp_err_to_name(ret));
        bme680_free_desc(dev);
        return ret;
    }

    ESP_LOGI(TAG, "BME680 configuration complete:");
    ESP_LOGI(TAG, "  - Temperature OSR: 2x");
    ESP_LOGI(TAG, "  - Pressure OSR: 4x");
    ESP_LOGI(TAG, "  - Humidity OSR: 1x");
    ESP_LOGI(TAG, "  - IIR Filter: Size 3");
    ESP_LOGI(TAG, "  - Heater: %d°C for %dms", BME680_HEATER_TEMP, BME680_HEATER_DUR);

    return ESP_OK;
}

/**
 * @brief Sensor task main loop
 *
 * Periodically reads BME680 sensor and queues data for CoAP transmission
 */
void sensor_task(void *pvParameters)
{
    ESP_LOGI(TAG, "Sensor task started");

    // Wait for Thread stack to fully initialize (avoid I2C conflicts during radio init)
    ESP_LOGI(TAG, "Waiting 5 seconds for Thread radio initialization to complete...");
    vTaskDelay(pdMS_TO_TICKS(5000));

    // Initialize BME680 sensor
    bme680_t sensor;
    memset(&sensor, 0, sizeof(bme680_t)); //Incializar estructura sensor

    ESP_LOGI(TAG, "Attempting BME680 initialization...");
    if (init_bme680(&sensor) != ESP_OK) {
        ESP_LOGE(TAG, "Critical: BME680 initialization failed, task terminating");
        ESP_LOGE(TAG, "Please check I2C scanner output above for diagnostics");
        vTaskDelete(NULL);
        return;
    }

    // Generate device ID (once at startup)
    char device_id[16];
    generate_device_id(device_id);

    ESP_LOGI(TAG, "Starting periodic measurements every %d seconds",
             SENSOR_READ_INTERVAL_MS / 1000);

    // Main measurement loop
    uint32_t measurement_count = 0;
    TickType_t last_wake_time = xTaskGetTickCount();

    while (1) {
        // Perform measurement (blocks until complete, typically 300-500ms)
        bme680_values_float_t values;
        esp_err_t ret = bme680_measure_float(&sensor, &values);

        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Measurement failed: %s", esp_err_to_name(ret));

            // Attempt sensor recovery (re-init if consecutive failures)
            // For now, just continue and try next measurement
            vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(SENSOR_READ_INTERVAL_MS));
            continue;
        }

        measurement_count++;

        // Apply calibration corrections
        float cal_temp, cal_humidity, cal_pressure;
        calibrate_all_readings(
            values.temperature,
            values.humidity,
            values.pressure / 100.0f,  // Convert Pa to hPa
            &cal_temp,
            &cal_humidity,
            &cal_pressure
        );

        // Log calibrated sensor readings
        ESP_LOGI(TAG, "Measurement #%lu:", measurement_count);
        ESP_LOGI(TAG, "  Temperature:  %.2f °C", cal_temp);
        ESP_LOGI(TAG, "  Pressure:     %.2f hPa", cal_pressure);
        ESP_LOGI(TAG, "  Humidity:     %.2f %%", cal_humidity);
        ESP_LOGI(TAG, "  Gas Resist:   %.0f Ω", values.gas_resistance);

        // Prepare sensor data structure (using CALIBRATED values)
        sensor_data_t data;
        memset(&data, 0, sizeof(sensor_data_t));

        strncpy(data.device_id, device_id, sizeof(data.device_id) - 1);
        data.temperature = cal_temp;
        data.pressure = cal_pressure;
        data.humidity = cal_humidity;
        data.gas_concentration = values.gas_resistance;

        // Queue sensor data for CoAP transmission
        if (xQueueSend(g_sensor_queue, &data, 0) == pdPASS) {
            ESP_LOGI(TAG, "Sensor data queued successfully (device_id: %s)", data.device_id);
        } else {
            ESP_LOGW(TAG, "Queue full, dropping oldest data");
            // Try to overwrite oldest entry by receiving first
            sensor_data_t dummy;
            xQueueReceive(g_sensor_queue, &dummy, 0);
            xQueueSend(g_sensor_queue, &data, 0);
        }

        // Sleep until next measurement interval (power-saving)
        vTaskDelayUntil(&last_wake_time, pdMS_TO_TICKS(SENSOR_READ_INTERVAL_MS));
    }

    // Cleanup (never reached in normal operation)
    bme680_free_desc(&sensor);
    vTaskDelete(NULL);
}
