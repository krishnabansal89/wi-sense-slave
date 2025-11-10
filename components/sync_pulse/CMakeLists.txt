# Register this directory as a component
idf_component_register(SRCS "sync_pulse.c"
                    INCLUDE_DIRS "."
                    REQUIRES driver esp_timer freertos log
                    )