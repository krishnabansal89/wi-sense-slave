#ifndef SYNC_PULSE_H
#define SYNC_PULSE_H

#include "esp_err.h"    // For error codes (ESP_OK)
#include <stdint.h>     // For uint64_t

/**
 * @brief Initializes the sync pulse input pin and ISR.
 *
 * @param gpio_num The GPIO pin number to listen on.
 * @return ESP_OK on success, or an error code on failure.
 */
esp_err_t sync_pulse_init(int gpio_num);

/**
 * @brief Gets the last captured sync pulse timestamp.
 *
 * This function is thread-safe.
 *
 * @return The 64-bit timestamp (in microseconds) from esp_timer_get_time().
 */
uint64_t sync_pulse_get_last_timestamp(void);

#endif // SYNC_PULSE_H