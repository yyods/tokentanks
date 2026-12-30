#include "display.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bsp/esp-bsp.h"
#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_check.h"
#include "esp_lcd_ek79007.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_ldo_regulator.h"
#include "esp_random.h"
#include "esp_lv_adapter.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "hal/dw_gdma_ll.h"
#include "hal/mipi_dsi_brg_ll.h"
#include "hal/mipi_dsi_host_ll.h"
#include "hal/mipi_dsi_phy_ll.h"
#include "light.h"
#include "soc/reg_base.h"
#include "touch.h"

static const char *TAG = "display";

enum { FRAMES = CONFIG_BSP_LCD_DPI_BUFFER_NUMS, FRAME_BYTES = BSP_LCD_H_RES * BSP_LCD_V_RES * 2 };
_Static_assert(FRAMES == 3, "find_position() asks for three frame buffers");

static struct {
    esp_lcd_dsi_bus_handle_t bus;
    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_handle_t panel;
} lcd;
static lv_display_t *screen;
static volatile bool repairing, repairs_alone;
static display_status_t status = {.clock = 52}; // like the board package, which ran on this board

typedef struct {
    enum { NOTHING, RIGHT, REPAIR, BARS, SLIP, SHAKE, CLOCK } what;
    int value;
} request_t;
static QueueHandle_t requests;

// ---- Start and stop the display hardware. Always on core 0: its interrupts stay on the core that starts it. ----

static esp_err_t start_hardware(void)
{
    static esp_ldo_channel_handle_t supply;
    if (!supply) {
        const esp_ldo_channel_config_t config = {.chan_id = BSP_MIPI_DSI_PHY_PWR_LDO_CHAN, .voltage_mv = BSP_MIPI_DSI_PHY_PWR_LDO_VOLTAGE_MV};
        ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&config, &supply), TAG, "supply");
    }
    const esp_lcd_dsi_bus_config_t bus = {.num_data_lanes = BSP_LCD_MIPI_DSI_LANE_NUM, .lane_bit_rate_mbps = BSP_LCD_MIPI_DSI_LANE_BITRATE_MBPS};
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus, &lcd.bus), TAG, "bus");
    const esp_lcd_dbi_io_config_t io = {.lcd_cmd_bits = 8, .lcd_param_bits = 8};
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(lcd.bus, &io, &lcd.io), TAG, "commands");

    esp_lcd_dpi_panel_config_t dpi = EK79007_1024_600_PANEL_60HZ_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);
    dpi.num_fbs = FRAMES;
    // The hardware can only divide 240 MHz, so it runs at 48 MHz in both cases. When asked for 52, ESP-IDF 5.5.5
    // gives its two halves slightly different timings. 48 with a shorter pause per line is exact, with the same
    // 60 pictures per second.
    dpi.dpi_clock_freq_mhz = status.clock;
    if (status.clock == 48) dpi.video_timing.hsync_front_porch = 56;
    ek79007_vendor_config_t vendor = {.mipi_config = {.dsi_bus = lcd.bus, .dpi_config = &dpi}};
    const esp_lcd_panel_dev_config_t panel = {
        .reset_gpio_num = BSP_LCD_RST, .rgb_ele_order = BSP_LCD_COLOR_SPACE, .bits_per_pixel = 16, .vendor_config = &vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ek79007(lcd.io, &panel, &lcd.panel), TAG, "panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(lcd.panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(lcd.panel), TAG, "init");
    // The driver's own message about missing pixels reads from flash inside an interrupt, which crashes while
    // flash is written. The watch task reads the same flag instead.
    mipi_dsi_brg_ll_enable_interrupt(&MIPI_DSI_BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN, false);
    return ESP_OK;
}

static esp_err_t restart_hardware(void)
{
    ESP_RETURN_ON_ERROR(esp_lv_adapter_sleep_prepare(), TAG, "detach");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_del(lcd.panel), TAG, "delete panel");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_io_del(lcd.io), TAG, "delete commands");
    // ESP-IDF 5.5.5 does not reset this part when the bus is deleted.
    mipi_dsi_host_ll_enable_video_mode(&MIPI_DSI_HOST, false);
    mipi_dsi_host_ll_power_on_off(&MIPI_DSI_HOST, false);
    mipi_dsi_phy_ll_power_on_off(&MIPI_DSI_HOST, false);
    ESP_RETURN_ON_ERROR(esp_lcd_del_dsi_bus(lcd.bus), TAG, "delete bus");
    gpio_set_level(BSP_LCD_RST, 0);
    gpio_set_direction(BSP_LCD_RST, GPIO_MODE_OUTPUT);
    vTaskDelay(pdMS_TO_TICKS(300));
    ESP_RETURN_ON_ERROR(start_hardware(), TAG, "start");
    return esp_lv_adapter_sleep_recover(screen, lcd.panel, lcd.io);
}

static void repair(void)
{
    const TickType_t start = xTaskGetTickCount();
    repairing = true;
    light_pause(true);
    const esp_err_t err = restart_hardware();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start the display again (%s): restarting the panel", esp_err_to_name(err));
        esp_restart();
    }
    vTaskDelay(pdMS_TO_TICKS(100)); // until the first complete picture is there
    repairing = false;
    light_pause(false);
    ++status.repairs;
    ESP_LOGW(TAG, "Display started again in %lu ms, %u bytes of this task's stack never used",
             (unsigned long)pdTICKS_TO_MS(xTaskGetTickCount() - start), (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

// ---- Where is the picture? ----

// A DMA channel copies each frame from memory into a small buffer (FIFO), and the display takes its pixels from
// there. Both count in steps of 8 bytes, or 4 pixels.
static int find_dma(void)
{
    for (int i = 0; i < 4; ++i) if (DW_GDMA.ch[i].dar0.val == MIPI_DSI_BRG_MEM_BASE) return i;
    return -1;
}

// In the pause between two frames, the DMA stops twice: for 400 us, when it has only looked ahead by its own 64
// steps, and for 580 us, when the buffer is full again. What it has read by then and what is no longer in the buffer
// is how far the display is ahead of the picture. That should never change.
static bool find_position(int *position)
{
    const int dma = find_dma();
    void *frame[FRAMES];
    if (dma < 0 || esp_lcd_dpi_panel_get_frame_buffer(lcd.panel, FRAMES, &frame[0], &frame[1], &frame[2]) != ESP_OK) return false;
    for (int i = 0; i < 60; ++i, vTaskDelay(1)) {
        for (int n = 0; n < 60; ++n) {
            const uint32_t address = DW_GDMA.ch[dma].sar0.val, waiting = mipi_dsi_brg_ll_get_fifo_depth(&MIPI_DSI_BRIDGE);
            esp_rom_delay_us(10); // the pause between two lines takes only 5 us
            if (address != DW_GDMA.ch[dma].sar0.val || waiting != mipi_dsi_brg_ll_get_fifo_depth(&MIPI_DSI_BRIDGE)) {
                if (n == 0) break; // in the middle of a picture
                continue;
            }
            for (int f = 0; f < FRAMES; ++f) {
                const uint32_t start = (uint32_t)frame[f];
                if (address > start + 64 * 8 && address < start + FRAME_BYTES) {
                    *position = ((int)(address - start) / 8 - (int)waiting) * 4;
                    return true;
                }
            }
        }
    }
    return false;
}

#if CONFIG_TOKENTANKS_DEBUG
// ---- Is every picture on time? ----

// When a frame has been copied, an interrupt starts the DMA for the next one. If it comes too late, the display has
// nothing to show. This timer looks 10,000 times per second how long the DMA has not moved, also while flash is written.
typedef struct { uint32_t time, address, waiting; } sample_t;
enum { SAMPLES = 2000 };
static sample_t samples[SAMPLES];
static volatile int recorded = SAMPLES;

static bool IRAM_ATTR on_probe(gptimer_handle_t timer, const gptimer_alarm_event_data_t *event, void *unused)
{
    static int dma;
    static uint32_t address, since;
    const uint32_t now = esp_timer_get_time();
    if (repairing) {
        since = now;
        return false;
    }
    if (DW_GDMA.ch[dma].dar0.val != MIPI_DSI_BRG_MEM_BASE) dma = (dma + 1) % 4;
    if (address != DW_GDMA.ch[dma].sar0.val) {
        address = DW_GDMA.ch[dma].sar0.val;
        if (since && now - since > DISPLAY_ALLOWS_US) ++status.late;
        since = now;
    }
    if (now - since > status.longest_stop) status.longest_stop = now - since;
    if (recorded < SAMPLES) {
        samples[recorded] = (sample_t){now, address, MIPI_DSI_BRIDGE.fifo_flow_status.val};
        ++recorded;
    }
    return false;
}

static void start_probe(void)
{
    gptimer_handle_t timer;
    const gptimer_config_t config = {.clk_src = GPTIMER_CLK_SRC_DEFAULT, .direction = GPTIMER_COUNT_UP, .resolution_hz = 1000000};
    const gptimer_event_callbacks_t callbacks = {.on_alarm = on_probe};
    const gptimer_alarm_config_t alarm = {.alarm_count = 100, .flags.auto_reload_on_alarm = true};
    ESP_ERROR_CHECK(gptimer_new_timer(&config, &timer));
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(timer, &callbacks, NULL));
    ESP_ERROR_CHECK(gptimer_set_alarm_action(timer, &alarm));
    ESP_ERROR_CHECK(gptimer_enable(timer));
    ESP_ERROR_CHECK(gptimer_start(timer));
}

// Raw numbers of the next 200 ms.
static void print_samples(void)
{
    void *frame[FRAMES];
    if (repairing || esp_lcd_dpi_panel_get_frame_buffer(lcd.panel, FRAMES, &frame[0], &frame[1], &frame[2]) != ESP_OK) return;
    recorded = 0;
    while (recorded < SAMPLES) vTaskDelay(10);
    printf("@frames %lx %lx %lx\n", (unsigned long)frame[0], (unsigned long)frame[1], (unsigned long)frame[2]);
    for (int i = 0; i < SAMPLES; ++i)
        printf("@%lu %lx %lx\n", (unsigned long)(samples[i].time - samples[0].time), (unsigned long)samples[i].address, (unsigned long)samples[i].waiting);
}

#endif

// Debug: holds the data back, as a busy memory or a blocked interrupt would.
static void slip(int microseconds)
{
    const int dma = find_dma();
    if (dma < 0) return;
    dw_gdma_ll_channel_suspend(&DW_GDMA, dma, true);
    esp_rom_delay_us(microseconds);
    dw_gdma_ll_channel_suspend(&DW_GDMA, dma, false);
}

// Debug: does that at random moments, for 20 us to 40 ms, and looks each time where the picture is.
static void shake(int times)
{
    int starved = 0, moved = 0, unknown = 0, right = status.position;
    for (int i = 0; i < times; ++i) {
        esp_task_wdt_reset();
        vTaskDelay(esp_random() % 17);
        esp_rom_delay_us(esp_random() % 1000);
        int stop = 20 << (esp_random() % 11), position = right;
        stop += esp_random() % stop;
        slip(stop);
        vTaskDelay(pdMS_TO_TICKS(40)); // two pictures
        if (MIPI_DSI_BRIDGE.int_raw.underrun_int_raw) {
            mipi_dsi_brg_ll_clear_interrupt_status(&MIPI_DSI_BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN);
            ++starved;
        }
        if (!find_position(&position)) {
            ++unknown;
        } else if (position != right) {
            ++moved;
            ESP_LOGW(TAG, "Stop %d, for %d us: the picture is at %d px", i, stop, position);
            repair();
        }
    }
    ESP_LOGI(TAG, "%d stops of the data: %d times out of pixels, %d times the picture moved for good, %d times not measured",
             times, starved, moved, unknown);
}

static void watch_task(void *unused)
{
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL)); // starting the display again can hang, and then only a restart helps
    int wrong = 0, repairs_in_a_row = 0;
    bool first = true;
    for (;;) {
        esp_task_wdt_reset();
        request_t request = {NOTHING};
        xQueueReceive(requests, &request, pdMS_TO_TICKS(1000));
        if (request.what == CLOCK) {
            status.clock = request.value;
            status.confirmed = false; // another timing can have another right position
            first = true;
        }
        if (request.what == REPAIR || request.what == CLOCK) repair();
        if (request.what == BARS) { // made by the display hardware itself, not from memory
            esp_lcd_dpi_panel_set_pattern(lcd.panel, MIPI_DSI_PATTERN_BAR_VERTICAL);
            vTaskDelay(pdMS_TO_TICKS(5000));
            esp_lcd_dpi_panel_set_pattern(lcd.panel, MIPI_DSI_PATTERN_NONE);
        }
        if (request.what == SLIP) slip(request.value);
        if (request.what == SHAKE) shake(request.value);

        if (MIPI_DSI_BRIDGE.int_raw.underrun_int_raw) {
            mipi_dsi_brg_ll_clear_interrupt_status(&MIPI_DSI_BRIDGE, MIPI_DSI_BRG_LL_EVENT_UNDERRUN);
            ++status.starved;
            ESP_LOGW(TAG, "The display ran out of pixels");
        }
        int position = 0;
        status.measured = find_position(&position);
        if (!status.measured) continue;
        if (first) {
            first = false;
            status.position = status.lowest = status.highest = position;
            ESP_LOGI(TAG, "Picture position: %d px", position);
        } else if (position != status.position) {
            ESP_LOGW(TAG, "Picture position changed from %d to %d px", status.position, position);
            status.position = position;
            status.lowest = LV_MIN(status.lowest, position);
            status.highest = LV_MAX(status.highest, position);
            ++status.moves;
        }
        if (request.what == RIGHT) {
            status.right_position = position;
            status.confirmed = true;
        }
        if (!status.confirmed || position == status.right_position) {
            wrong = repairs_in_a_row = 0;
        } else if (++wrong >= 3 && repairs_alone && repairs_in_a_row < 3) { // if three do not help, more will not either
            repair();
            wrong = 0;
            ++repairs_in_a_row;
        }
    }
}

// ---- For the rest of the program ----

void display_start(void)
{
    esp_lv_adapter_config_t adapter = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    adapter.task_core_id = 1; // LVGL blocks interrupts for a moment after each redraw, so it stays off the display's core
    adapter.task_stack_size = 12 * 1024; // of the usual 8 kB, the account details left only 2
    ESP_ERROR_CHECK(esp_lv_adapter_init(&adapter));
    ESP_ERROR_CHECK(bsp_display_brightness_init());
    ESP_ERROR_CHECK(start_hardware());
    const esp_lv_adapter_display_config_t config = {
        .panel = lcd.panel,
        .panel_io = lcd.io,
        .profile = {
            .interface = ESP_LV_ADAPTER_PANEL_IF_MIPI_DSI,
            .rotation = ESP_LV_ADAPTER_ROTATE_180, // otherwise the picture is upside down
            .hor_res = BSP_LCD_H_RES,
            .ver_res = BSP_LCD_V_RES,
            .buffer_height = 50,
        },
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
    };
    screen = esp_lv_adapter_register_display(&config);
    assert(screen);
    touch_start(screen);
    ESP_ERROR_CHECK(esp_lv_adapter_start());
#if CONFIG_TOKENTANKS_DEBUG
    start_probe();
#endif

    requests = xQueueCreate(4, sizeof(request_t));
    assert(requests);
    xTaskCreatePinnedToCore(watch_task, "display", 10240, NULL, 3, NULL, 0);
}

void display_get_status(display_status_t *out) { *out = status; }

const char *display_command(const char *line)
{
    request_t request = {NOTHING};
    if (!strcmp(line, "right")) request.what = RIGHT;
    else if (!strcmp(line, "repair")) request.what = REPAIR;
    else if (!strcmp(line, "bars")) request.what = BARS;
    else if (!strncmp(line, "slip ", 5)) request = (request_t){SLIP, atoi(line + 5)};
    else if (!strncmp(line, "shake ", 6)) request = (request_t){SHAKE, atoi(line + 6)};
    else if (!strcmp(line, "clock 48") || !strcmp(line, "clock 52")) request = (request_t){CLOCK, atoi(line + 6)};
#if CONFIG_TOKENTANKS_DEBUG
    else if (!strcmp(line, "samples")) print_samples();
    else if (!strncmp(line, "dark ", 5)) light_show(0, atoi(line + 5)); // it ends by itself
#endif
    else if (!strcmp(line, "zero")) status.moves = status.repairs = status.starved = status.late = status.longest_stop = 0;
    else if (!strcmp(line, "watch on")) repairs_alone = true;
    else if (!strcmp(line, "watch off")) repairs_alone = false;
    else return NULL;
    if (request.what != NOTHING && !xQueueSend(requests, &request, 0)) return "error the display is busy";
    return "ok";
}
