idf_component_register(SRCS "main.c"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES sync_pulse spi_comms csi_capture
                    REQUIRES nvs_flash
                    )

