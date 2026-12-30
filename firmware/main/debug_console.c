#include "debug_console.h"

#include <stdio.h>
#include <string.h>

#include "accounts.h"
#include "bsp/esp-bsp.h"
#include "cJSON.h"
#include "display.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_rom_crc.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "link.h"
#include "lvgl.h"
#include "lvgl_private.h"
#include "mbedtls/base64.h"
#include "network.h"
#include "server.h"
#include "settings.h"
#include "status.h"
#include "touch.h"
#include "update.h"
#include "wifi_screen.h"

// Every answer line starts with "@", so tools/board.py can tell it from the log. The last one is
// "@ok" or "@error <reason>".

typedef struct {
    uint8_t data[96];
    size_t used;
    int line;
    uint32_t crc;
} stream_t;

static void send_line(stream_t *s)
{
    unsigned char text[sizeof(s->data) / 3 * 4 + 1];
    size_t length;
    mbedtls_base64_encode(text, sizeof(text), &length, s->data, s->used);
    printf("@s %d %s\n", s->line++, text);
    s->crc = esp_rom_crc32_le(s->crc, s->data, s->used);
    s->used = 0;
}

// tools/board.py changes its rate at the same line. What another task logs meanwhile can arrive as rubbish, so that ends
// with a line of its own.
static void set_rate(uint32_t baud)
{
    fflush(stdout);
    uart_wait_tx_done(CONFIG_ESP_CONSOLE_UART_NUM, portMAX_DELAY);
    uart_set_baudrate(CONFIG_ESP_CONSOLE_UART_NUM, baud);
    vTaskDelay(pdMS_TO_TICKS(150));
    putchar('\n');
}

// Sends the picture as runs of equal pixels: the run's length minus 1, then its RGB565 color. At the usual rate, that
// would take 10 seconds.
static const char *send_screenshot(void)
{
    if (!bsp_display_lock(2000)) return "error the display is busy";
    const bool private = wifi_screen_private();
    lv_draw_buf_t *picture = private ? NULL : lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
    bsp_display_unlock();
    if (private) return "error not while somebody is typing a password";
    if (!picture) return "error not enough memory";
    const int width = picture->header.w, height = picture->header.h;
    printf("@shot-size %d %d\n", width, height);
    set_rate(2000000);
    static stream_t stream;
    memset(&stream, 0, sizeof(stream));
    int run = 0;
    uint16_t color = 0;
    for (int y = 0; y < height; ++y) {
        const uint16_t *row = (const uint16_t *)(picture->data + y * picture->header.stride);
        for (int x = 0; x < width; ++x) {
            if (run && (row[x] != color || run == 256)) {
                const uint8_t item[] = {run - 1, color & 255, color >> 8};
                memcpy(stream.data + stream.used, item, sizeof(item));
                stream.used += sizeof(item);
                if (stream.used == sizeof(stream.data)) send_line(&stream);
                run = 0;
            }
            color = row[x];
            ++run;
        }
    }
    const uint8_t item[] = {run - 1, color & 255, color >> 8};
    memcpy(stream.data + stream.used, item, sizeof(item));
    stream.used += sizeof(item);
    send_line(&stream);
    lv_draw_buf_destroy(picture);
    printf("@shot-end %08lx\n", (unsigned long)stream.crc);
    set_rate(CONFIG_ESP_CONSOLE_UART_BAUDRATE);
    return "ok";
}

static void print_item(const char *what, int x, int y, const char *text)
{
    flockfile(stdout); // no log message of another task in the middle
    printf("@%s %d %d ", what, x, y);
    for (; *text; ++text) putchar(*text == '\n' ? '|' : *text);
    putchar('\n');
    funlockfile(stdout);
}

// Prints every text and key on the screen with its middle, for tests with simulated fingers. What has been typed
// into a field stays secret. Only whether it can be read on the screen is printed.
static void look(const lv_obj_t *o)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const int x = (a.x1 + a.x2) / 2, y = (a.y1 + a.y2) / 2;
    if (lv_obj_check_type(o, &lv_textarea_class)) {
        print_item("field", x, y, lv_textarea_get_password_mode(o) ? "hidden" : "readable");
        return;
    }
    if (lv_obj_check_type(o, &lv_label_class)) print_item("text", x, y, lv_label_get_text(o));
    if (lv_obj_check_type(o, &lv_qrcode_class)) print_item("code", x, y, lv_obj_get_user_data((lv_obj_t *)o));
    if (lv_obj_check_type(o, &lv_buttonmatrix_class)) {
        const lv_buttonmatrix_t *keys = (const lv_buttonmatrix_t *)o;
        for (uint32_t i = 0; i < keys->btn_cnt; ++i) {
            const lv_area_t *k = &keys->button_areas[i];
            if (!(keys->ctrl_bits[i] & LV_BUTTONMATRIX_CTRL_HIDDEN))
                print_item("key", a.x1 + (k->x1 + k->x2) / 2, a.y1 + (k->y1 + k->y2) / 2, lv_buttonmatrix_get_button_text(o, i));
        }
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); ++i) look(lv_obj_get_child(o, i));
}

// "wifi wrong" tries the saved network with a wrong password. Without knowing its name, that tests a real failure.
static const char *join_wifi(const char *json)
{
    network_status_t net;
    network_get_status(&net);
    network_command("fake off"); // this is a real attempt
    cJSON *root = cJSON_Parse(json);
    const bool wrong = !strcmp(json, "wrong");
    const esp_err_t err = network_join(wrong ? net.ssid : cJSON_GetStringValue(cJSON_GetObjectItem(root, "ssid")),
                                       wrong ? "wrong password" : cJSON_GetStringValue(cJSON_GetObjectItem(root, "password")));
    cJSON_Delete(root);
    if (err != ESP_OK) return "error the name or password has a wrong length";
    while (network_get_join() == JOIN_RUNNING) vTaskDelay(pdMS_TO_TICKS(200));
    printf("@%s\n", network_join_text(network_get_join()));
    return "ok";
}

static const char *console_command(const char *line)
{
    if (!strncmp(line, "echo ", 5)) { // so that a program knows which answer is the one to its question
        printf("@%s\n", line + 5);
        return "ok";
    }
    if (!strcmp(line, "shot")) return send_screenshot();
    if (!strncmp(line, "wifi ", 5)) return join_wifi(line + 5);
    if (!strcmp(line, "look")) {
        if (!bsp_display_lock(2000)) return "error the display is busy";
        print_item("screen", 0, 0, lv_obj_get_user_data(lv_screen_active()));
        look(lv_screen_active());
        bsp_display_unlock();
        return "ok";
    }
    if (strcmp(line, "restart")) return NULL;
    printf("@ok\n");
    fflush(stdout);
    network_restart_panel();
}

// Each part of the program has its own commands. It returns NULL for the ones that it does not know.
static void run(const char *line)
{
    static const char *(*const parts[])(const char *) = {
        console_command, status_command, accounts_command, settings_command, server_command, display_command, touch_command, network_command, wifi_screen_command, update_command, link_command,
    };
    const char *answer = NULL;
    for (size_t i = 0; !answer && i < sizeof(parts) / sizeof(parts[0]); ++i) answer = parts[i](line);
    printf("@%s\n", answer ? answer : "error unknown command");
}

static void console_task(void *unused)
{
    static char line[256];
    for (;;) {
        if (!fgets(line, sizeof(line), stdin)) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0]) run(line);
        memset(line, 0, sizeof(line)); // it may have held the Wi-Fi password or the device key
    }
}

void debug_console_start(void)
{
    ESP_ERROR_CHECK(uart_driver_install(CONFIG_ESP_CONSOLE_UART_NUM, 1024, 0, 0, NULL, 0));
    uart_vfs_dev_use_driver(CONFIG_ESP_CONSOLE_UART_NUM);
    xTaskCreate(console_task, "console", 10240, NULL, 2, NULL);
}
