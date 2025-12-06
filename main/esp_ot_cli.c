/*
 * SPDX-FileCopyrightText: 2021-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 *
 * OpenThread Command Line Example
 *
 * This example code is in the Public Domain (or CC0 licensed, at your option.)
 *
 * Unless required by applicable law or agreed to in writing, this
 * software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
 * CONDITIONS OF ANY KIND, either express or implied.
*/

#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_types.h"
#include "esp_openthread.h"
#include "esp_openthread_cli.h"
#include "esp_openthread_lock.h"
#include "esp_openthread_netif_glue.h"
#include "esp_openthread_types.h"
#include "esp_ot_config.h"
#include "esp_vfs_eventfd.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "hal/uart_types.h"
#include "nvs_flash.h"
#include "openthread/cli.h"
#include "openthread/instance.h"
#include "openthread/logging.h"
#include "openthread/tasklet.h"
#include "openthread/thread.h"



// Thread client components
#include "sensor_data.h"
#include "sensor_task.h"
#include "coap_client.h"
#include "power_config.h"

#if CONFIG_OPENTHREAD_STATE_INDICATOR_ENABLE
#include "ot_led_strip.h"
#endif

#if CONFIG_OPENTHREAD_CLI_ESP_EXTENSION
#include "esp_ot_cli_extension.h"
#endif // CONFIG_OPENTHREAD_CLI_ESP_EXTENSION

#define TAG "ot_esp_cli"

// Global sensor data queue (defined here, declared in sensor_data.h)
QueueHandle_t g_sensor_queue = NULL;

static esp_netif_t *init_openthread_netif(const esp_openthread_platform_config_t *config)
{
    // 1. Obtener una configuración por defecto para una interfaz de red de tipo OpenThread.
    esp_netif_config_t cfg = ESP_NETIF_DEFAULT_OPENTHREAD();

    // 2. Crear una nueva instancia de esp_netif. En este punto, `netif` es un objeto genérico,
    // una "tarjeta de red virtual" vacía. Aún no está conectada a ningún hardware.
    esp_netif_t *netif = esp_netif_new(&cfg);
    assert(netif != NULL);
    ESP_ERROR_CHECK(esp_netif_attach(netif, esp_openthread_netif_glue_init(config)));

    return netif;
}

static void ot_task_worker(void *aContext)
{
    esp_openthread_platform_config_t config = {
        .radio_config = ESP_OPENTHREAD_DEFAULT_RADIO_CONFIG(),
        .host_config = ESP_OPENTHREAD_DEFAULT_HOST_CONFIG(),
        .port_config = ESP_OPENTHREAD_DEFAULT_PORT_CONFIG(),
    };

    // Initialize the OpenThread stack
    ESP_ERROR_CHECK(esp_openthread_init(&config));

#if CONFIG_OPENTHREAD_STATE_INDICATOR_ENABLE
    ESP_ERROR_CHECK(esp_openthread_state_indicator_init(esp_openthread_get_instance()));
#endif

#if CONFIG_OPENTHREAD_LOG_LEVEL_DYNAMIC
    // The OpenThread log level directly matches ESP log level
    (void)otLoggingSetLevel(CONFIG_LOG_DEFAULT_LEVEL);
#endif
    // Initialize the OpenThread cli
#if CONFIG_OPENTHREAD_CLI
    esp_openthread_cli_init();
#endif

    esp_netif_t *openthread_netif;
    // Initialize the esp_netif bindings
    openthread_netif = init_openthread_netif(&config);
    esp_netif_set_default_netif(openthread_netif);

#if CONFIG_OPENTHREAD_CLI_ESP_EXTENSION
    esp_cli_custom_command_init();
#endif // CONFIG_OPENTHREAD_CLI_ESP_EXTENSION

    // Run the main loop
#if CONFIG_OPENTHREAD_CLI
    esp_openthread_cli_create_task();
#endif
#if CONFIG_OPENTHREAD_AUTO_START
    // Configure Border Router Dataset programmatically
    // This ensures the device joins the correct Thread network
    const char *dataset_hex = "0e080000000000010000000300000f4a0300000e35060004001fffe00208dead00beef00cafe0708fd000db800a00000051000112233445566778899aabbccddeeff030e4f70656e5468726561642d455350010212340410104810e2315100afd6bc9215a6bfac530c0402a0f7f8"; // Replace with actual dataset from BR

    otOperationalDatasetTlvs dataset;
    otError error = OT_ERROR_NONE;

    // Check if there's an existing dataset
    error = otDatasetGetActiveTlvs(esp_openthread_get_instance(), &dataset);

    if (error != OT_ERROR_NONE || strlen(dataset_hex) > 0) {
        // No existing dataset OR we want to force BR dataset
        // Parse hex string to dataset
        memset(&dataset, 0, sizeof(dataset));

        if (strlen(dataset_hex) > 0) {
            // Convert hex string to bytes
            size_t hex_len = strlen(dataset_hex);
            dataset.mLength = hex_len / 2;

            for (size_t i = 0; i < dataset.mLength && i < OT_OPERATIONAL_DATASET_MAX_LENGTH; i++) {
                char byte_str[3] = {dataset_hex[i*2], dataset_hex[i*2+1], '\0'};
                dataset.mTlvs[i] = (uint8_t)strtol(byte_str, NULL, 16);
            }

            // Set the dataset
            error = otDatasetSetActiveTlvs(esp_openthread_get_instance(), &dataset);
            if (error == OT_ERROR_NONE) {
                ESP_LOGI(TAG, "Border Router dataset configured successfully");
            } else {
                ESP_LOGE(TAG, "Failed to set dataset: %d", error);
            }
        }
    }

    ESP_ERROR_CHECK(esp_openthread_auto_start(&dataset));
#endif

    // Start CoAP client task after OpenThread initialization
    // CoAP task will wait for network to be operational before sending data
    ESP_LOGI(TAG, "Starting CoAP client task...");
    xTaskCreate(coap_client_task, "coap_client", 4096, NULL, 6, NULL);

    esp_openthread_launch_mainloop();

    // Clean up
    esp_openthread_netif_glue_deinit();
    esp_netif_destroy(openthread_netif);

    esp_vfs_eventfd_unregister();
    vTaskDelete(NULL);
}

void app_main(void)
{
    // Used eventfds:
    // * netif
    // * ot task queue
    // * radio driver
    esp_vfs_eventfd_config_t eventfd_config = {
        .max_fds = 3,
    };

    // Erase NVS to force OpenThread to use the hardcoded dataset
    // This ensures we always use the Border Router's configuration
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    // FORCE erase to always use hardcoded dataset
    ESP_LOGI(TAG, "Erasing NVS to force Border Router dataset...");
    ESP_ERROR_CHECK(nvs_flash_erase());
    ESP_ERROR_CHECK(nvs_flash_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_vfs_eventfd_register(&eventfd_config));

    // Configure power management for 80 MHz operation (battery optimization)
    ESP_LOGI(TAG, "Configuring power management for 80 MHz operation...");
    ESP_ERROR_CHECK(configure_power_management());

    // Create sensor data queue
    g_sensor_queue = xQueueCreate(SENSOR_QUEUE_SIZE, sizeof(sensor_data_t));
    if (g_sensor_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create sensor data queue");
        abort();
    }
    ESP_LOGI(TAG, "Sensor queue created (size: %d)", SENSOR_QUEUE_SIZE);

    // Start sensor task
    ESP_LOGI(TAG, "Starting BME680 sensor task...");
    xTaskCreate(sensor_task, "sensor_task", 4096, NULL, 4, NULL);

    // Start OpenThread task
    xTaskCreate(ot_task_worker, "ot_cli_main", 10240, xTaskGetCurrentTaskHandle(), 5, NULL);
}
