#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include <string.h>
#include "nvs_flash.h"

#include <math.h> // We need this for atan2f
#ifndef PI
#define PI 3.14159265358979323846 // Define PI if not already
#endif // PI

#include "sync_pulse.h"
#include "spi_comms.h"
#include "csi_capture.h"
#include "state_manager.h"

static const char *TAG = "app_main";

static const uint8_t g_cal_source_mac[] = { 0xBA, 0xDE, 0x00, 0x00, 0x00, 0x01 }; // Unique MAC for calibration packets

#define SYNC_PULSE_GPIO_PIN  GPIO_NUM_4

static QueueHandle_t s_csi_data_queue;
volatile system_state_t g_current_state = STATE_IDLE;
static void main_logic_task(void *pvParameters);

#define CMD_SET_STATE_IDLE       0x01
#define CMD_SET_STATE_MONITORING 0x02
#define CMD_SET_STATE_CALIBRATE  0x03 
#define CMD_TX_CAL_PACKET        0x0A
#define CMD_GET_CAL_DATA         0x0B

static const uint8_t g_magic_fingerprint[] = { 0xAA, 0xBB, 0xCC, 0xDD };
#define MAGIC_FINGERPRINT_LEN 4
#define MAGIC_FINGERPRINT_OFFSET 0

static cal_data_buffer_t g_cal_buffer = {0};

static portMUX_TYPE g_cal_lock = portMUX_INITIALIZER_UNLOCKED;


static void clear_cal_buffer() {
    portENTER_CRITICAL(&g_cal_lock);
    g_cal_buffer.phase_deg_sum = 0.0f;
    g_cal_buffer.packet_count = 0;
    g_cal_buffer.rssi_sum = 0;
    g_cal_buffer.valid = false;
    portEXIT_CRITICAL(&g_cal_lock);
}

static bool payload_has_magic(const uint8_t *buf, size_t len) {
    if (!buf || !len) return false;
    for (size_t i = 0; i + MAGIC_FINGERPRINT_LEN <= len; ++i) {
        if (memcmp(buf + i, g_magic_fingerprint, MAGIC_FINGERPRINT_LEN) == 0) {
            return true;
        }
    }
    return false;
}


// SPI Callback function

void on_spi_data_received(const uint8_t *data, size_t length)
{
    if (length == 0) return; // No data

    // --- Define all possible replies ---
    uint8_t tx_msg_ok[] = "ACK_OK_FROM_SLAVE_1";
    uint8_t tx_msg_tx_ok[] = "ACK_TX_OK";
    uint8_t tx_msg_err_tx[] = "ERR_TX_FAIL";
    uint8_t tx_msg_err_unk[] = "ERR_UNKNOWN_CMD";
    uint8_t tx_msg_dummy[] = "ACK_DUMMY";

    // The first byte of any message from the Pi is our command
    uint8_t command = data[0]; 
    
    // This is our main state machine, controlled by the Pi
    switch (command) {
        case 0x00: // This is a dummy packet from the Pi
            spi_comms_load_tx_buffer(tx_msg_dummy, strlen((char*)tx_msg_dummy));
            break;

        case CMD_SET_STATE_IDLE:
            g_current_state = STATE_IDLE;
            spi_comms_load_tx_buffer(tx_msg_ok, strlen((char*)tx_msg_ok));
            ESP_LOGI(TAG, "SPI command: Entering IDLE state");
            break;

        case CMD_SET_STATE_MONITORING:
            g_current_state = STATE_MONITORING;
            spi_comms_load_tx_buffer(tx_msg_ok, strlen((char*)tx_msg_ok));
            ESP_LOGI(TAG, "SPI command: Entering MONITORING state");
            break;
            
        case CMD_SET_STATE_CALIBRATE:
            g_current_state = STATE_CALIBRATING;
            clear_cal_buffer(); // Clear old data
            spi_comms_load_tx_buffer(tx_msg_ok, strlen((char*)tx_msg_ok));
            ESP_LOGI(TAG, "SPI command: Entering CALIBRATING state");
            break;
            
        case CMD_TX_CAL_PACKET:
            ESP_LOGI(TAG, "SPI: Received command to TRANSMIT cal packet.");
            esp_err_t ret = csi_capture_send_cal_packet();
            
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Failed to send cal packet!");
                spi_comms_load_tx_buffer(tx_msg_err_tx, strlen((char*)tx_msg_err_tx));
            } else {
                spi_comms_load_tx_buffer(tx_msg_tx_ok, strlen((char*)tx_msg_tx_ok));
            }
            break; // We break here, we don't return

        case CMD_GET_CAL_DATA:
            ESP_LOGI(TAG, "SPI: Received command to GET cal data.");
            
            cal_snapshot_t snapshot_to_send = { .valid = false };

            portENTER_CRITICAL(&g_cal_lock);
            if (g_cal_buffer.valid && g_cal_buffer.packet_count > 0) {
                // Calculate the average
                snapshot_to_send.phase_deg = g_cal_buffer.phase_deg_sum / g_cal_buffer.packet_count;
                snapshot_to_send.rssi = g_cal_buffer.rssi_sum / g_cal_buffer.packet_count;
                snapshot_to_send.valid = true;
                ESP_LOGI(TAG, "CAL_DATA: Averaged %d packets. Phase: %.2f", g_cal_buffer.packet_count, snapshot_to_send.phase_deg);
            }
            clear_cal_buffer(); // Clear buffer after reading
            portEXIT_CRITICAL(&g_cal_lock);

            // --- *** BUG 1 FIX *** ---
            // Load the struct using the *correct* size
            spi_comms_load_tx_buffer((uint8_t*)&snapshot_to_send, sizeof(cal_snapshot_t));
            break; // We break here, we don't return

        default:
            ESP_LOGW(TAG, "SPI command: Unknown command received: 0x%02X", command);
            // --- *** BUG 2 FIX *** ---
            // Send a specific error for unknown commands
            spi_comms_load_tx_buffer(tx_msg_err_unk, strlen((char*)tx_msg_err_unk));
            break;
    }
    
    // NOTE: This function no longer has a 'return' in the middle.
    // Every case (even default) now loads a reply, and the
    // function exits normally. This is much cleaner.
}
static void main_logic_task(void *pvParameters){
    csi_packet_t csi_packet;
    
    ESP_LOGI(TAG, "Main logic task started. Waiting for CSI data...");

    while (1){

        if (xQueueReceive(s_csi_data_queue, &csi_packet, portMAX_DELAY) == pdTRUE) {
            
            // ESP_LOGI(TAG, "RX packet from MAC: %02X:%02X:%02X:%02X:%02X:%02X, payload_len=%d",
            //  csi_packet.source_mac[0], csi_packet.source_mac[1], 
            //  csi_packet.source_mac[2], csi_packet.source_mac[3],
            //  csi_packet.source_mac[4], csi_packet.source_mac[5],
            //  csi_packet.payload_len);


            //  Check if this is our callibiration packet
            bool is_cal_packet =
                payload_has_magic(csi_packet.payload, csi_packet.payload_len) ||
                (memcmp(csi_packet.source_mac, g_cal_source_mac, 6) == 0);

            if (g_current_state == STATE_CALIBRATING && is_cal_packet) {
                ESP_LOGI(TAG, "CALIBRATING: Received cal packet.");

                
                int8_t rssi = csi_packet.rx_ctrl.rssi; // Get RSSI from new location
                float phase_deg = 0.0f;

                if (csi_packet.csi_buf_len >= 22) { // Use our local length
                    int8_t i_val = csi_packet.csi_buf[20]; // Use our local buffer
                    int8_t q_val = csi_packet.csi_buf[21]; // Use our local buffer
                    phase_deg = atan2f((float)q_val, (float)i_val) * 180.0f / PI;
                }
                
                // Add this packet's data to the buffer (with protection)
                portENTER_CRITICAL(&g_cal_lock);
                g_cal_buffer.phase_deg_sum += phase_deg;
                g_cal_buffer.rssi_sum += rssi;
                g_cal_buffer.packet_count++;
                g_cal_buffer.valid = true;
                portEXIT_CRITICAL(&g_cal_lock);

                ESP_LOGI(TAG, "Got CALIBRATING Pkt! Seq Number: %d, RSSI: %d, ,  Phase_SC1: %.2f°",
                        csi_packet.rx_seq,
                        csi_packet.rx_ctrl.rssi,
                        phase_deg);
            }
            
            if (g_current_state == STATE_IDLE) {
                continue; // We're idle, so just drop the packet
            }

            else if (g_current_state == STATE_MONITORING && !is_cal_packet) {
                
                uint64_t corrected_timestamp = csi_packet.raw_timestamp - csi_packet.sync_timestamp;
                int8_t rssi = csi_packet.rx_ctrl.rssi; // Get RSSI from new location
                float phase_deg = 0.0f;

                if (csi_packet.csi_buf_len >= 22) { // Use our local length
                    int8_t i_val = csi_packet.csi_buf[20]; // Use our local buffer
                    int8_t q_val = csi_packet.csi_buf[21]; // Use our local buffer
                    phase_deg = atan2f((float)q_val, (float)i_val) * 180.0f / PI;
                }

                static int packet_count = 0;
                if (packet_count++ % 20 == 0) {
                    ESP_LOGI(TAG, "Got CSI Pkt! Seq Number: %d, RSSI: %d, TS_corrected: %llu, Phase_SC11: %.2f°",
                        csi_packet.rx_seq,
                        rssi, // Use the new variable
                        corrected_timestamp,
                        phase_deg);
                }
            }
        }
    }

}


void app_main(void)
{
    ESP_LOGI(TAG, "Application starting up...");

    // Initialize NVS Flash. This is required for Wi-Fi to work.
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    s_csi_data_queue = xQueueCreate(100, sizeof(csi_packet_t));

    if (s_csi_data_queue == NULL) {
        ESP_LOGE(TAG, "Failed to create CSI queue. Halting.");
        while(1);
    }

    ESP_LOGI(TAG, "Initializing components...");

    ret = sync_pulse_init(SYNC_PULSE_GPIO_PIN);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize sync_pulse component. Halting.");
        while(1) ;
    }

    ret = spi_comms_init(on_spi_data_received);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to initialize spi_comms component. Halting.");
        while(1) ;
    }

    ret = csi_capture_init(s_csi_data_queue, 4);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to init csi_capture. Halting.");
        while(1);
    }

    xTaskCreate(main_logic_task, "main_logic_task", 4096, NULL, 5, NULL);
    ESP_LOGI(TAG, "All components initialized. System is running.");
}