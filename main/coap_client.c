/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Thread Client - CoAP Client Implementation
 */

#include <string.h>
#include "coap_client.h"
#include "sensor_data.h"
#include "esp_log.h"
#include "esp_openthread.h"
#include "esp_openthread_lock.h"
#include "openthread/coap.h"
#include "openthread/thread.h"
#include "openthread/instance.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "COAP_CLIENT";

// CoAP configuration
#define COAP_URI_PATH_ALL "sensordata"
#define COAP_DEFAULT_PORT       5683
#define COAP_RESPONSE_TIMEOUT_MS  5000

// Content-Format for binary payload
#define COAP_CONTENT_FORMAT_OCTET_STREAM  42

// Statistics
static uint32_t s_messages_sent = 0;
static uint32_t s_messages_acked = 0;
static uint32_t s_messages_failed = 0;

/**
 * @brief Get device role as human-readable string
 */
static const char *role_to_string(otDeviceRole role)
{
    switch (role) {
        case OT_DEVICE_ROLE_DISABLED: return "Disabled";
        case OT_DEVICE_ROLE_DETACHED: return "Detached";
        case OT_DEVICE_ROLE_CHILD:    return "Child";
        case OT_DEVICE_ROLE_ROUTER:   return "Router";
        case OT_DEVICE_ROLE_LEADER:   return "Leader";
        default:                      return "Unknown";
    }
}

/**
 * @brief Wait for Thread network to become operational
 *
 * Blocks until device role is at least CHILD (connected to network)
 *
 * @return ESP_OK when network is operational
 */
static esp_err_t wait_for_thread_network(void)
{
    ESP_LOGI(TAG, "Waiting for Thread network to become operational...");

    otInstance *instance = esp_openthread_get_instance();
    otDeviceRole role;

    while (1) {
        esp_openthread_lock_acquire(portMAX_DELAY);
        role = otThreadGetDeviceRole(instance);
        esp_openthread_lock_release();

        if (role >= OT_DEVICE_ROLE_CHILD) {
            ESP_LOGI(TAG, "Thread network operational - Role: %s", role_to_string(role));
            return ESP_OK;
        }

        ESP_LOGD(TAG, "Current role: %s (waiting for CHILD or higher)", role_to_string(role));
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/**
 * @brief Get Border Router IPv6 address
 *
 * Strategy: Use the parent router's Mesh-Local RLOC address
 *
 * Why RLOC instead of Mesh-Local EID?
 * - RLOC is stable for Leaders/Routers (doesn't change while they maintain their role)
 * - RLOC is the standard for child-to-parent communication in Thread networks
 * - OpenThread doesn't provide API to query other devices' EID addresses
 * - The Border Router (Leader) RLOC won't change, making it reliable
 *
 * Address Format: <mesh-local-prefix>:0000:00ff:fe00:<RLOC16>
 * Example: fd2c:8785:de55:0001:0000:00ff:fe00:a400
 *
 * @param br_address Output buffer for Border Router IPv6 address
 * @return ESP_OK on success, ESP_FAIL if parent not found
 */
static esp_err_t get_border_router_address(otIp6Address *br_address)
{
    otInstance *instance = esp_openthread_get_instance();

    esp_openthread_lock_acquire(portMAX_DELAY);

    // Get parent router info (this is the Border Router for a child device)
    otRouterInfo parent_info;
    otError error = otThreadGetParentInfo(instance, &parent_info);

    if (error != OT_ERROR_NONE) {
        esp_openthread_lock_release();
        ESP_LOGE(TAG, "Failed to get parent info: %d", error);
        return ESP_FAIL;
    }

    uint16_t parent_rloc16 = parent_info.mRloc16;
    ESP_LOGI(TAG, "Parent RLOC16: 0x%04x", parent_rloc16);

    // Get mesh-local prefix
    const otMeshLocalPrefix *ml_prefix = otThreadGetMeshLocalPrefix(instance);
    ESP_LOGI(TAG, "Mesh-Local Prefix: %02x%02x:%02x%02x:%02x%02x:%02x%02x",
             ml_prefix->m8[0], ml_prefix->m8[1], ml_prefix->m8[2], ml_prefix->m8[3],
             ml_prefix->m8[4], ml_prefix->m8[5], ml_prefix->m8[6], ml_prefix->m8[7]);

    // Construct parent's Mesh-Local RLOC address
    // Format: <mesh-local-prefix>/64 + 0000:00ff:fe00:<RLOC16>
    memcpy(br_address->mFields.m8, ml_prefix->m8, 8);  // First 64 bits: mesh-local prefix
    br_address->mFields.m8[8] = 0x00;
    br_address->mFields.m8[9] = 0x00;
    br_address->mFields.m8[10] = 0x00;
    br_address->mFields.m8[11] = 0xff;
    br_address->mFields.m8[12] = 0xfe;
    br_address->mFields.m8[13] = 0x00;
    br_address->mFields.m8[14] = (parent_rloc16 >> 8) & 0xff;
    br_address->mFields.m8[15] = parent_rloc16 & 0xff;

    esp_openthread_lock_release();

    // Log BR address
    ESP_LOGI(TAG, "Border Router RLOC: %02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x:%02x%02x",
             br_address->mFields.m8[0], br_address->mFields.m8[1],
             br_address->mFields.m8[2], br_address->mFields.m8[3],
             br_address->mFields.m8[4], br_address->mFields.m8[5],
             br_address->mFields.m8[6], br_address->mFields.m8[7],
             br_address->mFields.m8[8], br_address->mFields.m8[9],
             br_address->mFields.m8[10], br_address->mFields.m8[11],
             br_address->mFields.m8[12], br_address->mFields.m8[13],
             br_address->mFields.m8[14], br_address->mFields.m8[15]);

    ESP_LOGI(TAG, "Using Mesh-Local RLOC (stable for Leader/Router role)");

    return ESP_OK;
}

/**
 * @brief CoAP response handler
 *
 * Called when ACK or response is received from Border Router
 */
static void coap_response_handler(void *context, otMessage *message,
                                   const otMessageInfo *message_info, otError result)
{
    (void)context;
    (void)message_info;

    if (result == OT_ERROR_NONE) {
        s_messages_acked++;

        // Check response code
        otCoapCode response_code = otCoapMessageGetCode(message);
        ESP_LOGI(TAG, "CoAP ACK received (code: %d.%02d) - Total: %lu/%lu (%.1f%% success)",
                 response_code >> 5, response_code & 0x1f,
                 s_messages_acked, s_messages_sent,
                 (float)s_messages_acked * 100.0f / s_messages_sent);
    } else {
        s_messages_failed++;
        ESP_LOGW(TAG, "CoAP transmission failed: %d - Total failures: %lu/%lu",
                 result, s_messages_failed, s_messages_sent);
    }
}

/**
 * @brief Send sensor data to Border Router via CoAP POST
 *
 * @param data Sensor data to transmit
 * @param br_address Border Router IPv6 address
 * @return ESP_OK on successful transmission, ESP_FAIL on error
 */
static esp_err_t send_sensor_data_coap(const sensor_data_t *data, const otIp6Address *br_address)
{
    otInstance *instance = esp_openthread_get_instance();
    otError error = OT_ERROR_NONE;

    esp_openthread_lock_acquire(portMAX_DELAY);

    // Create CoAP message
    otMessage *request = otCoapNewMessage(instance, NULL);
    if (request == NULL) {
        esp_openthread_lock_release();
        ESP_LOGE(TAG, "Failed to allocate CoAP message");
        return ESP_FAIL;
    }

    // Initialize as Confirmable POST request
    otCoapMessageInit(request, OT_COAP_TYPE_CONFIRMABLE, OT_COAP_CODE_POST);
    otCoapMessageGenerateToken(request, 2);

    // Add URI-Path options: "sensordata"
    error = otCoapMessageAppendUriPathOptions(request, COAP_URI_PATH_ALL);
    if (error != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to append URI path 'sensor': %d", error);
        otMessageFree(request);
        esp_openthread_lock_release();
        return ESP_FAIL;
    }

    // Add Content-Format option (application/octet-stream)
    error = otCoapMessageAppendContentFormatOption(request, COAP_CONTENT_FORMAT_OCTET_STREAM);
    if (error != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to append Content-Format option: %d", error);
        otMessageFree(request);
        esp_openthread_lock_release();
        return ESP_FAIL;
    }

    // Set payload marker
    error = otCoapMessageSetPayloadMarker(request);
    if (error != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to set payload marker: %d", error);
        otMessageFree(request);
        esp_openthread_lock_release();
        return ESP_FAIL;
    }

    // Append binary sensor data as payload
    error = otMessageAppend(request, data, sizeof(sensor_data_t));
    if (error != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to append payload: %d", error);
        otMessageFree(request);
        esp_openthread_lock_release();
        return ESP_FAIL;
    }

    // Prepare message info (destination address and port)
    otMessageInfo message_info;
    memset(&message_info, 0, sizeof(message_info));
    memcpy(&message_info.mPeerAddr, br_address, sizeof(otIp6Address));
    message_info.mPeerPort = COAP_DEFAULT_PORT;

    // Send CoAP request
    error = otCoapSendRequest(instance, request, &message_info,
                              coap_response_handler, NULL);

    esp_openthread_lock_release();

    if (error != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to send CoAP request: %d", error);
        s_messages_failed++;
        return ESP_FAIL;
    }

    s_messages_sent++;

    ESP_LOGI(TAG, "CoAP POST sent - Device: %s, T: %.2f°C, H: %.2f%%, P: %.2f hPa, G: %.0f Ω",
             data->device_id, data->temperature, data->humidity,
             data->pressure, data->gas_concentration);

    return ESP_OK;
}

/**
 * @brief CoAP client task main loop
 *
 * Reads sensor data from queue and transmits to Border Router
 */
void coap_client_task(void *pvParameters)
{
    ESP_LOGI(TAG, "CoAP client task started");

    // Wait for Thread network to be operational
    if (wait_for_thread_network() != ESP_OK) {
        ESP_LOGE(TAG, "Failed to join Thread network, task terminating");
        vTaskDelete(NULL);
        return;
    }

    // Initialize CoAP stack
    otInstance *instance = esp_openthread_get_instance();
    esp_openthread_lock_acquire(portMAX_DELAY);
    otError error = otCoapStart(instance, OT_DEFAULT_COAP_PORT);
    esp_openthread_lock_release();

    if (error != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to start CoAP: %d", error);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "CoAP stack initialized successfully");

    // Get Border Router address (leader)
    otIp6Address br_address;
    otError xd = otIp6AddressFromString("fd00:db8:a0:0:ab39:65c2:c715:6081", &br_address);
    if (xd != OT_ERROR_NONE) {
        ESP_LOGE(TAG, "Failed to parse hardcoded Border Router address: %d", xd);
        vTaskDelete(NULL);
        return;
    }
    else {
        ESP_LOGI(TAG, "Using hardcoded Border Router address: %s","fd00:db8:a0:0:ab39:65c2:c715:6081");
    }

    /*if (get_border_router_address(&br_address) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get Border Router address, task terminating");
        vTaskDelete(NULL);
        return;
    }*/

    ESP_LOGI(TAG, "CoAP client ready - waiting for sensor data...");

    // Main transmission loop
    sensor_data_t data;

    while (1) {
        // Block on queue until sensor data available (power-efficient)
        if (xQueueReceive(g_sensor_queue, &data, portMAX_DELAY) == pdPASS) {

            // Send sensor data via CoAP
            esp_err_t ret = send_sensor_data_coap(&data, &br_address);

            if (ret != ESP_OK) {
                ESP_LOGW(TAG, "Failed to send sensor data, will retry on next reading");
            }

            // Brief delay to allow ACK processing (OpenThread stack handling)
            vTaskDelay(pdMS_TO_TICKS(100));

            // Periodically log statistics
            if (s_messages_sent % 10 == 0) {
                ESP_LOGI(TAG, "Statistics: Sent=%lu, ACKed=%lu, Failed=%lu (%.1f%% success rate)",
                         s_messages_sent, s_messages_acked, s_messages_failed,
                         (float)s_messages_acked * 100.0f / (s_messages_sent > 0 ? s_messages_sent : 1));
            }
        }
    }

    // Cleanup (never reached)
    vTaskDelete(NULL);
}
