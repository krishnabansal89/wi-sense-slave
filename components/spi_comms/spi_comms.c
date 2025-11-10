#include "spi_comms.h"
#include "driver/spi_slave.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "spi_comms";

#define GPIO_HSPI_MISO  GPIO_NUM_10 // D10 on your pinout
#define GPIO_HSPI_MOSI  GPIO_NUM_7  // D4 on your pinout

#define GPIO_SPI_MOSI   GPIO_NUM_10 // D10
#define GPIO_SPI_MISO   GPIO_NUM_9  // D9
#define GPIO_SPI_SCK    GPIO_NUM_8  // D8
#define GPIO_SPI_CS     GPIO_NUM_7  // D4 (Using D4 as CS)

static WORD_ALIGNED_ATTR uint8_t g_spi_tx_buffer[SPI_BUFFER_SIZE];
static WORD_ALIGNED_ATTR uint8_t g_spi_rx_buffer[SPI_BUFFER_SIZE];

static spi_rx_callback_t g_rx_callback = NULL;

static portMUX_TYPE g_tx_lock = portMUX_INITIALIZER_UNLOCKED;

static void spi_task (void *pvParameters)
{
    ESP_LOGI(TAG, "SPI slave task started.");

    spi_slave_transaction_t trans;
    memset(&trans, 0, sizeof(trans));

    while (true){
        trans.length = SPI_BUFFER_SIZE * 8; // Length is in bits
        trans.tx_buffer = g_spi_tx_buffer;
        trans.rx_buffer = g_spi_rx_buffer;

        esp_err_t ret = spi_slave_transmit(SPI2_HOST, &trans, portMAX_DELAY);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "SPI slave transmit failed: %s", esp_err_to_name(ret));
        } else {
            ESP_LOGD(TAG, "SPI transaction complete. Received %d bytes.", trans.trans_len / 8);

            // Notify main (if a callback is registered)
            if (g_rx_callback != NULL) {
                // Call the main callback function with the received data
                g_rx_callback(g_spi_rx_buffer, trans.trans_len / 8);
            }
        }
    }

}

esp_err_t spi_comms_load_tx_buffer(uint8_t *data, size_t length)
{
    if (length > SPI_BUFFER_SIZE) {
        return ESP_ERR_INVALID_ARG;
    }
    
    portENTER_CRITICAL(&g_tx_lock);
    memset(g_spi_tx_buffer, 0, SPI_BUFFER_SIZE); // Clear old data
    memcpy(g_spi_tx_buffer, data, length);       // Copy new data
    portEXIT_CRITICAL(&g_tx_lock);
    
    return ESP_OK;
}

esp_err_t spi_comms_init( spi_rx_callback_t rx_callback) {
    
    ESP_LOGI(TAG, "Initializing SPI slave component...");

    g_rx_callback = rx_callback;

    gpio_set_pull_mode(GPIO_SPI_MOSI, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(GPIO_SPI_SCK, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(GPIO_SPI_CS, GPIO_PULLUP_ONLY);

    spi_bus_config_t buscfg = {
        .mosi_io_num = GPIO_SPI_MOSI,
        .miso_io_num = GPIO_SPI_MISO,
        .sclk_io_num = GPIO_SPI_SCK,
        .quadwp_io_num = -1, // Not used
        .quadhd_io_num = -1, // Not used
        .max_transfer_sz = SPI_BUFFER_SIZE,
    };

    spi_slave_interface_config_t slvcfg = {
        .spics_io_num = GPIO_SPI_CS,
        .flags = 0,
        .queue_size = 3, // We'll queue 3 transactions
        .mode = 0,       // SPI mode 0
    };

    esp_err_t ret = spi_slave_initialize(SPI2_HOST, &buscfg, &slvcfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize SPI slave: %s", esp_err_to_name(ret));
        return ret;
    }
    xTaskCreate(spi_task, "spi_task", 4096, NULL, 5, NULL);

    ESP_LOGI(TAG, "SPI slave component initialized successfully.");
    return ESP_OK;
}