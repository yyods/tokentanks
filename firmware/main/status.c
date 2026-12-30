#include "status.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "accounts.h"
#include "bsp/esp-bsp.h"
#include "display.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_core_dump.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_psram.h"
#include "esp_random.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "light.h"
#include "link.h"
#include "lvgl.h"
#include "network.h"
#include "nvs.h"
#include "programs.h"
#include "server.h"
#include "settings.h"
#include "touch.h"
#include "update.h"

static const char *TAG = "status";

// ---- Facts ----

static volatile bool stress_on;
static volatile uint32_t flash_writes;
static uint32_t starts, flash_size;
static char last_start[96];

static void find_last_start(void)
{
    const char *text = "other";
    bool crashed = false;
    switch (esp_reset_reason()) {
    case ESP_RST_POWERON: text = "power on or reset"; break;
    case ESP_RST_SW: text = "restarted by the program"; break;
    case ESP_RST_PANIC: text = "CRASH"; crashed = true; break;
    case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: text = "STUCK"; crashed = true; break;
    case ESP_RST_BROWNOUT: text = "POWER TOO LOW"; break;
    default: break;
    }
    strlcpy(last_start, text, sizeof(last_start));
    char reason[64] = "";
    esp_core_dump_summary_t *crash = crashed ? malloc(sizeof(*crash)) : NULL; // more than 1 kB
    if (crash && esp_core_dump_image_check() == ESP_OK && esp_core_dump_get_summary(crash) == ESP_OK) {
        esp_core_dump_get_panic_reason(reason, sizeof(reason));
        snprintf(last_start, sizeof(last_start), "%s in task %.15s: %s", text, crash->exc_task, reason);
    }
    free(crash);
    ESP_LOGI(TAG, "Last start: %s", last_start);
}

const char *status_last_start(void) { return last_start; }

// ---- Memory ----

// The internal memory is small, and some parts of ESP-IDF end the program when they get none. Shortest is the part that
// hardware can reach by itself (DMA). A request that fails is always a fault, so it is counted
enum { INSIDE = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, FOR_DMA = INSIDE | MALLOC_CAP_DMA };
static volatile uint32_t denied;
static volatile size_t denied_size;
static volatile uint32_t denied_caps;

static void on_denied(size_t size, uint32_t caps, const char *unused)
{
    denied_size = size;
    denied_caps = caps;
    ++denied;
}

static void tell_memory(char *out, size_t size)
{
    const int n = snprintf(out, size, "%u kB inside, %u for DMA (%u at the lowest)", (unsigned)(heap_caps_get_free_size(INSIDE) >> 10),
                           (unsigned)(heap_caps_get_free_size(FOR_DMA) >> 10), (unsigned)(heap_caps_get_minimum_free_size(FOR_DMA) >> 10));
    if (denied) snprintf(out + n, size - (size_t)n, ", DENIED %u times, last %u bytes of kind %x", (unsigned)denied, (unsigned)denied_size, (unsigned)denied_caps);
}

// So many bytes of its stack each task has never used. When there are none left, the panel crashes
static void tell_stacks(char *out, size_t size)
{
    static const char *const tasks[] = {"lvgl", "swdraw", "touch", "sys_evt", "keeper", "link"};
    size_t n = (size_t)snprintf(out, size, "server %u", server_stack());
    if (programs_stack()) n += (size_t)snprintf(out + n, size - n, ", programs %u", programs_stack());
    for (size_t i = 0; i < sizeof(tasks) / sizeof(*tasks) && n < size; ++i) {
        const TaskHandle_t task = xTaskGetHandle(tasks[i]);
        if (task) n += (size_t)snprintf(out + n, size - n, ", %s %u", tasks[i], (unsigned)uxTaskGetStackHighWaterMark(task));
    }
}

int status_facts(fact_t f[ALL_FACTS])
{
    int n = 0;
    char text[40];
    seen_t computers[SEEN];
    const time_t now = panel_time();
    accounts_computers(computers);
    if (!computers[0].name[0]) f[n].name = "Reports", strlcpy(f[n++].value, "none yet", sizeof(f->value));
    for (int i = 0; i < 6 && computers[i].name[0]; ++i) {
        f[n].name = i ? "" : "Reports";
        tell_ago(text, sizeof(text), computers[i].at, now);
        snprintf(f[n++].value, sizeof(f->value), now ? "%.32s, %s" : "%.32s", computers[i].name, text);
    }

    network_status_t net;
    network_get_status(&net);
    f[n].name = "Wi-Fi";
    snprintf(f[n++].value, sizeof(f->value), "%s%s%s", net.ssid, net.ssid[0] ? ": " : "", net.text);
    const unsigned up = esp_timer_get_time() / 1000000;
    link_status_t link;
    link_get_status(&link);
    if (link.state != LINK_NONE) { // without its name, because this ends up in logs
        const bool open = link.state == LINK_OPEN;
        tell_age(text, sizeof(text), ((int64_t)up - link.since) / MINUTE);
        f[n].name = "Server";
        snprintf(f[n++].value, sizeof(f->value), "%sconnected for %s%s%s", open ? "" : "not ", text, open ? "" : ". ", open ? "" : link_text(link.state));
    }
    f[n].name = "Clock";
    struct tm local;
    settings_t settings;
    settings_get(&settings);
    if (now) strftime(text, sizeof(text), "%a %d %b %Y %H:%M:%S", localtime_r(&now, &local));
    if (now) snprintf(f[n++].value, sizeof(f->value), "%s (%.50s)", text, settings.zone);
    else strlcpy(f[n++].value, "waiting for internet time", sizeof(f->value));
    f[n].name = "Running";
    snprintf(f[n++].value, sizeof(f->value), "%u:%02u:%02u, start number %lu", up / 3600, up / 60 % 60, up % 60, (unsigned long)starts);
    f[n].name = "Last start";
    strlcpy(f[n++].value, last_start, sizeof(f->value));
    f[n].name = "Software";
    snprintf(f[n++].value, sizeof(f->value), "%s%s, ESP-IDF %s, board package %s", esp_app_get_description()->version,
             update_on_trial() ? " (on trial)" : "", esp_get_idf_version(), BOARD_PACKAGE_VERSION);
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    f[n].name = "Chip";
    snprintf(f[n++].value, sizeof(f->value), "ESP32-P4 v%d.%d, %d cores, %lu MHz", chip.revision / 100, chip.revision % 100,
             chip.cores, (unsigned long)esp_rom_get_cpu_ticks_per_us());
    f[n].name = "Memory";
    const int said = snprintf(f[n].value, sizeof(f->value), "%lu MB flash, %u MB PSRAM, free: %u MB and ", (unsigned long)(flash_size >> 20),
                              (unsigned)(esp_psram_get_size() >> 20), (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 20));
    tell_memory(f[n++].value + said, sizeof(f->value) - (size_t)said);

    display_status_t picture;
    display_get_status(&picture);
    const char *place = !picture.measured ? "not measured"
        : !picture.confirmed ? "position" : picture.position == picture.right_position ? "right, position" : "SHIFTED, position";
    f[n].name = "Picture";
    snprintf(f[n++].value, sizeof(f->value), "%s %d (%d to %d), %lu moves, %lu repairs, starved %lu s, %d MHz", place,
             picture.position, picture.lowest, picture.highest, (unsigned long)picture.moves, (unsigned long)picture.repairs,
             (unsigned long)picture.starved, picture.clock);
#if CONFIG_TOKENTANKS_DEBUG // nothing measures this in a release build
    f[n].name = "Its data";
    snprintf(f[n++].value, sizeof(f->value), "%lu pictures late, longest stop %lu us of %d allowed", (unsigned long)picture.late,
             (unsigned long)picture.longest_stop, DISPLAY_ALLOWS_US);
#endif
    f[n].name = "Light";
    light_tell(f[n++].value, sizeof(f->value));
    touch_status_t touch;
    touch_get_status(&touch);
    f[n].name = "Touch";
    if (!touch.found) strlcpy(f[n++].value, "THE TOUCH CHIP DOES NOT ANSWER", sizeof(f->value));
    else snprintf(f[n++].value, sizeof(f->value), "works, longest pause %lu ms, %lu fingers given up", (unsigned long)touch.longest_pause, (unsigned long)touch.given_up);
    f[n].name = "Stacks";
    tell_stacks(f[n++].value, sizeof(f->value));
    if (flash_writes) f[n].name = "Load test", snprintf(f[n++].value, sizeof(f->value), "%s, %lu flash writes", stress_on ? "running" : "off", (unsigned long)flash_writes);
    return n;
}

static void count_start(void)
{
    nvs_handle_t nvs;
    if (nvs_open("test", NVS_READWRITE, &nvs) != ESP_OK) return;
    nvs_get_u32(nvs, "starts", &starts);
    nvs_set_u32(nvs, "starts", ++starts);
    nvs_commit(nvs);
    nvs_close(nvs);
}

// ---- Load test: writes to flash and redraws all the time. Both are suspected of shifting the picture. ----

static void redraw(lv_timer_t *unused) { lv_obj_invalidate(lv_screen_active()); }

static void stress_task(void *unused)
{
    bsp_display_lock(-1);
    lv_timer_t *const timer = lv_timer_create(redraw, 33, NULL);
    bsp_display_unlock();
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "programs_1");
    static uint8_t data[4096];
    esp_fill_random(data, sizeof(data));
    const size_t free_part = 512 * 1024; // behind the programs, which are never larger than their other partition
    size_t offset = 0;
    while (part && stress_on) {
        const size_t at = part->size - free_part + offset;
        if (esp_partition_erase_range(part, at, sizeof(data)) != ESP_OK || esp_partition_write(part, at, data, sizeof(data)) != ESP_OK) {
            ESP_LOGE(TAG, "Flash write failed at %u", (unsigned)offset);
            break;
        }
        ++flash_writes;
        offset = (offset + sizeof(data)) % free_part; // spreads the wear
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    bsp_display_lock(-1);
    lv_timer_delete(timer);
    bsp_display_unlock();
    stress_on = false;
    vTaskDelete(NULL);
}

// ---- For the rest of the program ----

void status_start(void)
{
    heap_caps_register_failed_alloc_callback(on_denied);
    count_start();
    find_last_start();
    esp_flash_get_physical_size(NULL, &flash_size);
}

void status_keep(void)
{
    static int64_t next;
    if (esp_timer_get_time() < next) return;
    next = esp_timer_get_time() + 60000000;
    char stacks[96], memory[96];
    tell_stacks(stacks, sizeof(stacks));
    tell_memory(memory, sizeof(memory));
    ESP_LOGI(TAG, "Free: %s, %u kB in one piece. Stacks, bytes never used: %s", memory,
             (unsigned)(heap_caps_get_largest_free_block(FOR_DMA) >> 10), stacks);
}

const char *status_command(const char *line)
{
    if (!strcmp(line, "status")) {
        fact_t facts[ALL_FACTS];
        network_status_t net;
        network_get_status(&net);
        const int n = status_facts(facts);
        for (int i = 0; i < n; ++i) // without the name of the network, because this ends up in logs
            printf("@%-10s  %s\n", facts[i].name, strcmp(facts[i].name, "Wi-Fi") ? facts[i].value : net.text);
    } else if (!strcmp(line, "stress on")) {
        if (stress_on) return "ok";
        display_command("zero");
        // A smaller stack could land in the chip's fast 8 kB (SPM), and a flash write from there ends the program
        stress_on = xTaskCreate(stress_task, "stress", 8192, NULL, 3, NULL) == pdPASS;
    } else if (!strcmp(line, "stress off")) {
        stress_on = false;
    } else if (!strcmp(line, "memory")) { // also begins the lowest values anew
        for (int i = 0; i < 2; ++i) {
            multi_heap_info_t m;
            heap_caps_get_info(&m, i ? FOR_DMA : INSIDE);
            printf("@%-8s %u bytes free, %u in one piece, %u at the lowest\n", i ? "for DMA" : "inside", (unsigned)m.total_free_bytes, (unsigned)m.largest_free_block, (unsigned)m.minimum_free_bytes);
        }
        heap_caps_monitor_local_minimum_free_size_start();
    } else if (!strcmp(line, "hog")) { // nothing that runs may need memory for DMA. Until the next start, there is none
        for (size_t n = 8192; n >= 64; n /= 2) while (heap_caps_malloc(n, FOR_DMA)) {}
        denied = 0;
    } else if (!strcmp(line, "crash")) {
        abort();
    } else return NULL;
    return "ok";
}
