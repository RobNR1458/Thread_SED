/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Thread Client - CoAP Client for Border Router Communication
 */

#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief CoAP client task entry point
 *
 * This task performs the following operations:
 * 1. Wait for Thread network to become operational (CHILD or ROUTER role)
 * 2. Discover Border Router IPv6 address (Thread leader)
 * 3. Read sensor_data_t from queue
 * 4. Construct CoAP POST message with binary payload
 * 5. Send to Border Router at coap://[BR_IPv6]/sensor/data
 * 6. Handle confirmable message responses and retransmissions
 * 7. Log transmission success/failure
 *
 * Task configuration:
 * - Priority: 6 (highest - network timing sensitive)
 * - Stack size: 4096 bytes
 * - Blocks on queue when no data available
 *
 * CoAP message format:
 * - Type: CON (Confirmable)
 * - Method: POST (0.02)
 * - URI-Path: "sensor/data"
 * - Content-Format: application/octet-stream (42)
 * - Payload: sensor_data_t (52 bytes binary)
 *
 * Power optimization:
 * - Task blocks on queue (no CPU when idle)
 * - Uses OpenThread automatic retransmission
 * - Sleeps briefly after transmission to allow ACK processing
 *
 * @param pvParameters Task parameters (unused, pass NULL)
 */
void coap_client_task(void *pvParameters);

#ifdef __cplusplus
}
#endif
