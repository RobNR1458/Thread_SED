/*
 * SPDX-FileCopyrightText: 2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * BME680 Sensor Calibration Header
 */

#ifndef SENSOR_CALIBRATION_H
#define SENSOR_CALIBRATION_H

#include <math.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Calibration parameters for BME680 sensor
 *
 * These offsets compensate for:
 * - Self-heating from gas heater (~1-1.5°C)
 * - MCU thermal influence (~3-5°C)
 * - Enclosure effects (varies)
 *
 * CALIBRATION PROCEDURE:
 * 1. Place sensor in same environment as reference thermometer
 * 2. Wait 30 minutes for thermal equilibrium
 * 3. Calculate: TEMP_OFFSET = (sensor_reading - reference_reading)
 * 4. For humidity: Use automatic compensation (no manual adjustment needed)
 *
 * EXAMPLE:
 * - Sensor reads: 22.93°C
 * - Reference: 10°C (VERIFY this is INDOOR, not outdoor weather!)
 * - TEMP_OFFSET = 22.93 - 10.0 = 12.93°C
 */

// Temperature offset in °C (positive = sensor reads too high)
//
// CALIBRATION NOTES:
// - Exterior temp: 10°C (Windows widget)
// - Sensor reads: 22.93°C
// - Expected indoor (no heating): 17-21°C
// - Offset sources: ESP32-C6 (~4°C) + Gas heater (~2°C) + Indoor delta (~3°C)
//
// RECOMMENDED: Start with 5.0°C (MCU + heater + thermal influence)
// If you have a reference indoor thermometer, use: (sensor_reading - reference)
#define BME680_TEMP_OFFSET_C   5.0f  // Configured offset

// Humidity compensation enabled (automatic calculation)
#define BME680_HUMIDITY_COMPENSATION_ENABLED  1

// Pressure offset (usually not needed, BME680 is factory calibrated)
#define BME680_PRESSURE_OFFSET_HPA  0.0f

/**
 * @brief Apply temperature calibration offset
 *
 * @param raw_temp Raw temperature from sensor (°C)
 * @return Calibrated temperature (°C)
 */
static inline float calibrate_temperature(float raw_temp)
{
    return raw_temp - BME680_TEMP_OFFSET_C;
}

/**
 * @brief Apply humidity compensation based on temperature correction
 *
 * Physical principle: Relative humidity depends on temperature.
 * When sensor is hotter than ambient, it measures correct absolute humidity
 * but incorrect relative humidity (RH decreases as temperature increases).
 *
 * This uses Magnus-Tetens approximation for saturation vapor pressure:
 * RH_actual = RH_measured * (e_s(T_actual) / e_s(T_measured))
 *
 * Simplified exponential approximation:
 * RH_corrected = RH_raw * exp((17.67 * ΔT) / (243.5 + T_avg))
 *
 * Where:
 * - ΔT = temperature offset (positive if sensor reads high)
 * - T_avg = average of measured and actual temperature
 *
 * @param raw_humidity Raw humidity from sensor (%)
 * @param raw_temp Raw temperature from sensor (°C)
 * @param temp_offset Temperature offset applied (°C)
 * @return Compensated relative humidity (%)
 */
static inline float compensate_humidity(float raw_humidity, float raw_temp, float temp_offset)
{
#if BME680_HUMIDITY_COMPENSATION_ENABLED
    // Magnus-Tetens coefficients
    const float a = 17.67f;
    const float b = 243.5f;

    // Average temperature for better approximation
    float t_avg = raw_temp - (temp_offset / 2.0f);

    // Calculate humidity correction factor
    // exp((a * ΔT) / (b + T_avg))
    float correction_factor = expf((a * temp_offset) / (b + t_avg));

    // Apply correction
    float corrected_humidity = raw_humidity * correction_factor;

    // Clamp to valid range [0, 100]
    if (corrected_humidity > 100.0f) {
        corrected_humidity = 100.0f;
    } else if (corrected_humidity < 0.0f) {
        corrected_humidity = 0.0f;
    }

    return corrected_humidity;
#else
    return raw_humidity;  // No compensation
#endif
}

/**
 * @brief Apply pressure calibration offset
 *
 * Note: BME680 pressure sensor is factory calibrated and typically
 * does not require offset correction unless verified against a
 * calibrated barometer at known altitude.
 *
 * @param raw_pressure Raw pressure from sensor (hPa)
 * @return Calibrated pressure (hPa)
 */
static inline float calibrate_pressure(float raw_pressure)
{
    return raw_pressure + BME680_PRESSURE_OFFSET_HPA;
}

/**
 * @brief Complete calibration of all sensor readings
 *
 * @param raw_temp Raw temperature (°C)
 * @param raw_humidity Raw humidity (%)
 * @param raw_pressure Raw pressure (hPa)
 * @param cal_temp Output calibrated temperature (°C)
 * @param cal_humidity Output calibrated humidity (%)
 * @param cal_pressure Output calibrated pressure (hPa)
 */
static inline void calibrate_all_readings(
    float raw_temp, float raw_humidity, float raw_pressure,
    float *cal_temp, float *cal_humidity, float *cal_pressure)
{
    // Temperature correction (must be first)
    *cal_temp = calibrate_temperature(raw_temp);

    // Humidity compensation (depends on temperature correction)
    *cal_humidity = compensate_humidity(raw_humidity, raw_temp, BME680_TEMP_OFFSET_C);

    // Pressure correction (independent)
    *cal_pressure = calibrate_pressure(raw_pressure);
}

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_CALIBRATION_H */
