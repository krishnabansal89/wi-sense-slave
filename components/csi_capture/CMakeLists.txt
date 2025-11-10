idf_component_register(SRCS "csi_capture.c"
                    INCLUDE_DIRS "."
                    # This component has many dependencies
                    REQUIRES freertos
                             esp_wifi
                             esp_timer
                             esp_event
                             esp_netif
                             sync_pulse
                             log          # For ESP_LOG macros
)