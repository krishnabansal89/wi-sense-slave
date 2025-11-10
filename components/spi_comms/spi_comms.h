#ifndef SPI_COMMS_H
#define SPI_COMMS_H

#include "esp_err.h"    // For error codes (ESP_OK)
#include <stdint.h>     // For uint8_t, uint16_t
#include <stddef.h>     // For size_t

#define SPI_BUFFER_SIZE 128

// @brief Callback function type.
typedef void (*spi_rx_callback_t)(const uint8_t* data, size_t length);

esp_err_t spi_comms_init(spi_rx_callback_t rx_callback);

esp_err_t spi_comms_load_tx_buffer(uint8_t *data, size_t length);


#endif // SPI_COMMS_H