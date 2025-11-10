#ifndef CSI_CAPTURE_H
#define CSI_CAPTURE_H

#include "esp_wifi_types.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#define MAX_CSI_BUF_LEN 256  // Max CSI data length
#define MAX_PAYLOAD_LEN 256 // Max payload (we only need ~8 bytes)

typedef struct {
    // 1. All the data we need (no pointers!)
    wifi_pkt_rx_ctrl_t rx_ctrl; // The full rx_ctrl struct
    uint64_t raw_timestamp;
    uint64_t sync_timestamp;
    uint8_t source_mac[6];
    uint16_t rx_seq;
    
    // 2. Our *own* buffers for the pointer-based data
    uint16_t csi_buf_len;
    int8_t csi_buf[MAX_CSI_BUF_LEN];
    
    uint16_t payload_len;
    uint8_t payload[MAX_PAYLOAD_LEN];

} csi_packet_t;

esp_err_t csi_capture_init(QueueHandle_t data_queue , uint8_t channel);

esp_err_t csi_capture_stop(void);

esp_err_t csi_capture_send_cal_packet(void);

#endif // CSI_CAPTURE_H