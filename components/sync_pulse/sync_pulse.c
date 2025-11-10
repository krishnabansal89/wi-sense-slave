#include "sync_pulse.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"  // For FreeRTOS types
#include "freertos/portmacro.h" // For portMUX_TYPE (spinlocks)
#include "esp_log.h"


static const char *TAG = "sync_pulse";

static volatile uint64_t g_last_sync_time = 0;

static portMUX_TYPE g_sync_lock = portMUX_INITIALIZER_UNLOCKED;

static void IRAM_ATTR on_sync_pulse_isr(void *arg)
{
    // 1. Enter a critical section. This is the ISR-safe version.
    portENTER_CRITICAL_ISR(&g_sync_lock);

    // 2. The *only* thing we do: get the current time and store it.
    // This is the most time-critical part of the entire project.
    g_last_sync_time = esp_timer_get_time();

    // 3. Exit the critical section.
    portEXIT_CRITICAL_ISR(&g_sync_lock);
}

uint64_t sync_pulse_get_last_timestamp(void)
{
    uint64_t ts;

    // 1. Enter a critical section. This is the non-ISR version.
    // This prevents the main loop from reading the 64-bit value
    // at the same moment the ISR is writing it.
    portENTER_CRITICAL(&g_sync_lock);

    // 2. Copy the value to a local variable.
    ts = g_last_sync_time;

    // 3. Exit the critical section.
    portEXIT_CRITICAL(&g_sync_lock);

    return ts;
}

esp_err_t sync_pulse_init(int gpio_num)
{
    ESP_LOGI(TAG, "Initializing sync pulse on GPIO %d", gpio_num);

    // 1. Configure the GPIO pin
    gpio_config_t io_conf;
    io_conf.intr_type = GPIO_INTR_POSEDGE;  // *** IMPORTANT ***
                                            // We use FALLING because your 74HC240
                                            // is an INVERTING buffer.
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pin_bit_mask = (1ULL << gpio_num);
    io_conf.pull_down_en = 1;               // *** CHANGED *** Use a pull-down to keep
                                            // the line stable LOW.
    io_conf.pull_up_en = 0;
    esp_err_t ret = gpio_config(&io_conf);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to configure GPIO: %s", esp_err_to_name(ret));
        return ret;
    }

    // 2. Install the global GPIO ISR service.
    // This needs to be done only once per application.
    // We can add a flag here to make sure.
    static bool isr_service_installed = false;
    if (!isr_service_installed) {
        ret = gpio_install_isr_service(0); // 0 = default priority
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Failed to install ISR service: %s", esp_err_to_name(ret));
            return ret;
        }
        isr_service_installed = true;
    }


    // 3. Attach our specific ISR function to our specific GPIO pin.
    ret = gpio_isr_handler_add(gpio_num, on_sync_pulse_isr, (void *)gpio_num);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add ISR handler: %s", esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "Sync pulse component initialized successfully.");
    return ESP_OK;
}