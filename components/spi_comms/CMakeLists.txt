# Register this directory as a component
idf_component_register(SRCS "spi_comms.c"
                    INCLUDE_DIRS "."
                    # We need 'driver' for SPI and 'log' for logging
                    REQUIRES driver log freertos
                    )