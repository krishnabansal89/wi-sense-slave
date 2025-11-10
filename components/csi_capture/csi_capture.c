#include "csi_capture.h"
#include "esp_wifi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "string.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "sync_pulse.h"

static const char *TAG = "csi_capture";
static QueueHandle_t s_csi_queue = NULL;
static uint8_t s_wifi_channel = 1;

static uint8_t DRAM_ATTR g_cal_packet[] = {
    // 802.11 Data Frame Header (24 bytes - NO QoS Control field)
    
    0x80, 0x00, // Frame Control: Beacon
    0x00, 0x00, // Duration
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, // Destination: Broadcast
    0xBA, 0xDE, 0x00, 0x00, 0x00, 0x01, // Source: Our MAC
    0xBA, 0xDE, 0x00, 0x00, 0x00, 0x01, // BSSID: Same as source
    0x00, 0x00, // Sequence Control
    
    // Beacon Frame Body (minimal)
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // Timestamp
    0x64, 0x00, // Beacon Interval (100 TUs)
    0x01, 0x04, // Capability Info
    
    // SSID Element (empty)
    0x00, 0x00, // Tag 0 (SSID), Length 0
    
    // Our Magic VSE
    0xDD, 0x08, 
    0x00, 0x1A, 0x11,
    0x01,
    0xAA, 0xBB, 0xCC, 0xDD

};

static void IRAM_ATTR wifi_csi_cb(void *ctx , wifi_csi_info_t *info){

    // if queue isn't initialized, return
    if (!s_csi_queue || !info ) {
        return;
    }

    csi_packet_t packet;

    packet.raw_timestamp = esp_timer_get_time();
    packet.sync_timestamp = sync_pulse_get_last_timestamp();
    memcpy(&packet.rx_ctrl, &info->rx_ctrl, sizeof(wifi_pkt_rx_ctrl_t));
    memcpy(packet.source_mac, info->mac, 6);
    packet.rx_seq = info->rx_seq;

    if (info->buf && info->len > 0) {
        // Find how much to copy (the smaller of our buffer or their data)
        uint16_t len_to_copy = (info->len > MAX_CSI_BUF_LEN) ? MAX_CSI_BUF_LEN : info->len;
        memcpy(packet.csi_buf, info->buf, len_to_copy);
        packet.csi_buf_len = len_to_copy;
    } else {
        packet.csi_buf_len = 0;
    }


    if (info->payload && info->payload_len > 0) {
        uint16_t len_to_copy = (info->payload_len > MAX_PAYLOAD_LEN) ? MAX_PAYLOAD_LEN : info->payload_len;
        memcpy(packet.payload, info->payload, len_to_copy);
        packet.payload_len = len_to_copy;
    } else {
        packet.payload_len = 0;
    }

    if (s_csi_queue) {
    // Task context (CSI cb is *not* an ISR)
    BaseType_t ok = xQueueSend(s_csi_queue, &packet, 0);
    if (ok != pdTRUE) {
        ESP_LOGI(TAG, "CSI queue full, dropping packet");
    }
}

}
static void wifi_event_handler(void* arg, esp_event_base_t event_base,int32_t event_id, void* event_data)
{
    if (event_id==WIFI_EVENT_STA_START){
        ESP_LOGI(TAG, "STA interface started. Configuring sniffer...");

        uint8_t mac[6];
        esp_wifi_get_mac(WIFI_IF_STA, mac);
        ESP_LOGI(TAG, "STA MAC: %02x:%02x:%02x:%02x:%02x:%02x", 
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

        ESP_LOGI(TAG, "Enabling promiscuous mode on STA interface.");


        ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));

        ESP_LOGI(TAG, "Setting promiscuous filter for DATA packets.");
        wifi_promiscuous_filter_t filter = { .filter_mask =
            WIFI_PROMIS_FILTER_MASK_ALL  };
        ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filter));

        

        ESP_LOGI(TAG, "Setting CSI config (LLTF, no_filter).");
        wifi_csi_config_t csi_config = {
            .lltf_en = true,
            .htltf_en = true,
            .stbc_htltf2_en = false,
            .ltf_merge_en = true,
            .channel_filter_en = false,
            .manu_scale = false,
            .shift = 0,
            .dump_ack_en = false,
        };

        ESP_ERROR_CHECK(esp_wifi_set_csi_config(&csi_config));

        ESP_LOGI(TAG, "Registering CSI callback.");
        ESP_ERROR_CHECK(esp_wifi_set_csi_rx_cb(wifi_csi_cb, NULL));

        ESP_LOGI(TAG, "Enabling CSI capture.");
        ESP_ERROR_CHECK(esp_wifi_set_csi(true));
        
        ESP_LOGI(TAG, "Receiver (STA) configuration complete.");
    }
    else if (event_id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "AP interface started. Transmitter is ready.");

        uint8_t mac[6];
        esp_wifi_get_mac(WIFI_IF_AP, mac);
        ESP_LOGI(TAG, "AP MAC: %02x:%02x:%02x:%02x:%02x:%02x", 
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

        // We don't need to do anything else.
        // The AP is now ready to be *used* for TX.
        ESP_ERROR_CHECK(esp_wifi_set_max_tx_power(78));
    }
}

esp_err_t csi_capture_init(QueueHandle_t data_queue , uint8_t channel){
    
    if (!data_queue) {
        ESP_LOGE(TAG, "Data queue is NULL");
        return ESP_ERR_INVALID_ARG;
    }
    s_csi_queue = data_queue;
    s_wifi_channel = channel;

    ESP_LOGI(TAG, "Initializing CSI Capture...");    

    
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());

    // --- 2. Create the two network interfaces ---
    esp_netif_create_default_wifi_sta(); // This is our "ear"
    esp_netif_create_default_wifi_ap();  // This is our "mouth"

    wifi_init_config_t cfg  = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                               &wifi_event_handler, NULL));
    
    wifi_config_t ap_config = {
        .ap = {
            .ssid = "calibration_ap_dummy", // Dummy SSID
            .ssid_len = 0,
            .password = "",
            .channel = s_wifi_channel,      // *** Must be same channel as STA ***
            .authmode = WIFI_AUTH_OPEN,
            .max_connection = 0,            // Don't allow connections
        },
    };

    // --- 6. Configure the STA (Receiver) ---
    // We just need a default config. We are not connecting.
    wifi_config_t sta_config = {
        .sta = {
            .channel = s_wifi_channel,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_config));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_config));

    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "APSTA mode initialized. Waiting for events...");
    
    return ESP_OK;
}

esp_err_t csi_capture_stop(void)
{
    ESP_LOGI(TAG, "Stopping CSI capture...");
    s_csi_queue = NULL; 
    
    ESP_ERROR_CHECK(esp_wifi_set_csi(false));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(false));
    ESP_ERROR_CHECK(esp_wifi_stop());
    ESP_ERROR_CHECK(esp_wifi_deinit());

    ESP_ERROR_CHECK(esp_event_loop_delete_default());
    ESP_ERROR_CHECK(esp_netif_deinit());

    return ESP_OK;
}


esp_err_t csi_capture_send_cal_packet(void)
{
    ESP_LOGI(TAG, "Injecting magic calibration packet...");
    ESP_LOGI(TAG, "Packet size: %d bytes", sizeof(g_cal_packet));
    ESP_LOGI(TAG, "Using channel: %d", s_wifi_channel);

    
    // We transmit this raw packet using our AP ("mouth") interface.
    // The 'true' at the end enables TXDone ACK, which is good practice.
    
    esp_err_t ret = esp_wifi_80211_tx(WIFI_IF_AP, g_cal_packet, sizeof(g_cal_packet), true);    
    
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to inject packet: %s", esp_err_to_name(ret));
    }
    return ret;
}