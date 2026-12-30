#include "touch.h"

#include <stdio.h>

#include "bsp/esp-bsp.h"
#include "bsp/touch.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "esp_timer.h"
#include "follow.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "touch";

enum { MAX_FINGERS = 5, SIMULATED = 2 };
static touch_status_t status;

typedef struct { bool down; int x, y; } event_t;
static QueueHandle_t events; // what LVGL has not seen yet

typedef struct { int finger; bool down; int x, y; } simulated_t;
static QueueHandle_t simulated; // debug: what simulated fingers do

// The fingers on the glass. The chip says when it has news, and until then the last ones count. ESP-IDF's driver
// takes back that sign even when there was no news, which can wipe out the moment a finger is lifted. So this
// reads the chip itself.
static int read_chip(esp_lcd_touch_handle_t chip, finger_t *out)
{
    enum { NEWS = 0x814E }; // bit 7: there is news, bits 0 to 3: number of fingers. Then 8 bytes for each.
    static finger_t fingers[MAX_FINGERS];
    static int count;
    static int64_t heard;
    uint8_t news = 0, data[MAX_FINGERS][8];
    const int64_t now = esp_timer_get_time();
    if (esp_lcd_panel_io_rx_param(chip->io, NEWS, &news, 1) == ESP_OK && (news & 0x80)) {
        const int n = news & 15;
        if (n <= MAX_FINGERS && (n == 0 || esp_lcd_panel_io_rx_param(chip->io, NEWS + 1, data, n * 8) == ESP_OK)) {
            if (count) status.longest_pause = LV_MAX(status.longest_pause, (uint32_t)((now - heard) / 1000));
            heard = now;
            count = n;
            for (int i = 0; i < n; ++i) fingers[i] = (finger_t){data[i][0] & 15, data[i][1] | data[i][2] << 8, data[i][3] | data[i][4] << 8};
        }
        esp_lcd_panel_io_tx_param(chip->io, NEWS, (uint8_t[]){0}, 1);
    } else if (count && now - heard > 500000) {
        ++status.given_up;
        count = 0;
    }
    if (count) status.by_hand = now;
    for (int i = 0; i < count; ++i) out[i] = fingers[i];
    return count;
}

// Looks a hundred times a second, as often as the chip has news.
static void touch_task(void *chip)
{
    follow_t state = {0};
    event_t told = {0};
    simulated_t hand[SIMULATED] = {0}, change;
    TickType_t last = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&last, pdMS_TO_TICKS(10));
        finger_t fingers[MAX_FINGERS + SIMULATED], shown = {0};
        int n = read_chip(chip, fingers);
        // One thing for each look. The console can be late, and then a landing and its lifting arrive together.
        if (simulated && xQueueReceive(simulated, &change, 0)) hand[change.finger] = change;
        for (int i = 0; i < SIMULATED; ++i)
            if (hand[i].down) fingers[n++] = (finger_t){16 + i, hand[i].x, hand[i].y};
        const bool down = follow(&state, fingers, n, &shown);
        const event_t now = {down, down ? shown.x : told.x, down ? shown.y : told.y};
        if (told.down && !down) status.lifted = esp_timer_get_time();
        if ((now.down != told.down || now.x != told.x || now.y != told.y) && xQueueSend(events, &now, 0)) told = now;
    }
}

// LVGL looks only between two redraws, and a quick tap can be shorter than that. So it gets everything that has
// happened since its last look, one thing after the other.
static void tell_lvgl(lv_indev_t *unused, lv_indev_data_t *data)
{
    static event_t last;
    xQueueReceive(events, &last, 0);
    data->point = (lv_point_t){last.x, last.y};
    data->state = last.down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = uxQueueMessagesWaiting(events) > 0;
}

void touch_start(lv_display_t *screen)
{
    const bsp_touch_config_t config = {0}; // not mirrored, unlike the board package's own default
    esp_lcd_touch_handle_t chip;
    const esp_err_t err = bsp_touch_new(&config, &chip);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "The touch chip does not answer (%s). Going on without touch.", esp_err_to_name(err));
        return;
    }
    events = xQueueCreate(64, sizeof(event_t));
    assert(events);
    ESP_ERROR_CHECK(esp_lv_adapter_lock(-1));
    lv_indev_t *finger = lv_indev_create();
    lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(finger, screen);
    lv_indev_set_read_cb(finger, tell_lvgl);
    lv_timer_set_period(lv_indev_get_read_timer(finger), 10);
    esp_lv_adapter_unlock();
    xTaskCreate(touch_task, "touch", 4096, chip, 10, NULL); // comes before LVGL's task, which has priority 6
    status.found = true;
}

void touch_get_status(touch_status_t *out) { *out = status; }

const char *touch_command(const char *line)
{
    simulated_t s = {0};
    if (sscanf(line, "finger %d %d %d", &s.finger, &s.x, &s.y) == 3) s.down = true;
    else if (sscanf(line, "lift %d", &s.finger) != 1) return NULL;
    if (s.finger < 0 || s.finger >= SIMULATED) return "error there are only the fingers 0 and 1";
    if (!simulated) simulated = xQueueCreate(16, sizeof(s));
    return xQueueSend(simulated, &s, pdMS_TO_TICKS(1000)) ? "ok" : "error touch does not work";
}
