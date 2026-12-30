#include "accounts.h"
#include "bsp/esp-bsp.h"
#include "debug_console.h"
#include "display.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_newlib.h"
#include "esp_rom_sys.h"
#include "esp_rom_uart.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "home_screen.h"
#include "light.h"
#include "link.h"
#include "network.h"
#include "nvs_flash.h"
#include "server.h"
#include "settings.h"
#include "soc/hp_sys_clkrst_struct.h"
#include "soc/sdmmc_struct.h"
#include "status.h"
#include "update.h"

// esp_restart() resets the two cores, but not the bus between the memory and the card controller, which has the Wi-Fi chip on its
// other side. In the middle of a packet that bus got stuck, and the panel had no Wi-Fi until its power was switched off (BOARD.md).
// So every planned restart ends in reset_chip(), with a reset of the whole chip. Before, a task of the highest rank takes the other
// core and lets nothing else in. So no new packet begins, and the last one can end.
static IRAM_ATTR void hold_core(void *held)
{
    portDISABLE_INTERRUPTS();
    *(volatile bool *)held = true;
    for (;;) {}
}

static void reset_chip(void)
{
    static volatile bool held;
    esp_sync_timekeeping_timers(); // so that the panel knows the time afterwards. ESP-IDF's own handler for that gets no turn any more
    if (xTaskCreatePinnedToCore(hold_core, "hold", 2048, (void *)&held, configMAX_PRIORITIES - 1, NULL, !xPortGetCoreID()) == pdPASS)
        for (int i = 0; i < 100000 && !held; ++i) esp_rom_delay_us(1); // no vTaskDelay(): core 0 counts the time for both
    esp_rom_output_tx_wait_idle(CONFIG_ESP_CONSOLE_UART_NUM); // the last words for the log
    portDISABLE_INTERRUPTS();
    // The packet that is under way: about 50 microseconds. Without a clock, the controller must not be asked
    for (int i = 0; i < 5000 && HP_SYS_CLKRST.soc_clk_ctrl1.reg_sdmmc_sys_clk_en && SDMMC.idsts.idsts_fsm > 1; ++i) esp_rom_delay_us(1);
    esp_rom_software_reset_system();
}

static void keeper(void *unused)
{
    accounts_load_history();
    for (;; vTaskDelay(pdMS_TO_TICKS(1000))) {
        if (!update_on_trial()) settings_save(), accounts_save(), accounts_save_history(); // the version before has to find all as it was
        server_keep(); // the first reports come after this
        status_keep();
        update_keep();
    }
}

void app_main(void)
{
    ESP_ERROR_CHECK(esp_register_shutdown_handler(reset_chip)); // the first one here is the last one that runs
    update_start();
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        // Unusable for this version, so the panel could never start again. Any other error may pass, and
        // must not cost the saved settings. And a new version must not cost them either: this ends its trial.
        if (update_on_trial()) esp_restart();
        ESP_LOGE("app", "The saved settings cannot be used (%s). Starting with empty ones.", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
    status_start();
    update_load();
    settings_load();
    accounts_load();
    server_init();
    display_start();
    // From here on, an ordinary malloc() of more than 1 kB takes the PSRAM. Before, the network stack used up the internal
    // memory when many computers asked at once, also the part that is there for DMA (BOARD.md). Not any earlier: the display's
    // interrupt also runs while flash is written, and then nothing in the PSRAM can be read.
    heap_caps_malloc_extmem_enable(1024);
    network_start();
    link_start();
    bsp_display_lock(-1);
    home_screen_show();
    light_start();
    bsp_display_unlock();
    ESP_LOGI("app", "The home screen is on");
    xTaskCreate(keeper, "keeper", 8192, NULL, 3, NULL);
#if CONFIG_TOKENTANKS_DEBUG
    debug_console_start();
#endif
}
