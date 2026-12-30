#include "programs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "miniz.h"
#include "update.h"

static const char *TAG = "programs";

enum { PORT = 81, LIST = 4096, PIECE = 4096 }; // the list comes first, then the packed programs
static const esp_partition_t *partition;
static char *list;
static TaskHandle_t task;

const char *programs_list(void) { return list; }
unsigned programs_stack(void) { return task ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0; }

const esp_partition_t *programs_place(int slot)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, slot ? "programs_1" : "programs");
}

static void load_list(void)
{
    partition = programs_place(update_slot());
    char *const text = heap_caps_calloc(1, LIST + 1, MALLOC_CAP_SPIRAM);
    if (!partition || !text || esp_partition_read(partition, 0, text, LIST) != ESP_OK) return free(text);
    cJSON *const o = cJSON_Parse(text); // after a new start with an empty partition, there is no list
    if (cJSON_IsArray(cJSON_GetObjectItemCaseSensitive(o, "systems"))) list = text;
    else free(text);
    cJSON_Delete(o);
}

typedef struct { size_t at, packed, size; } program_t;

static bool find_program(const char *system, program_t *out)
{
    cJSON *const o = list ? cJSON_Parse(list) : NULL;
    const cJSON *p;
    bool found = false;
    cJSON_ArrayForEach(p, cJSON_GetObjectItemCaseSensitive(o, "systems")) {
        const char *const name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(p, "system"));
        if (!name || strcmp(name, system)) continue;
        out->at = (size_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(p, "at"));
        out->packed = (size_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(p, "packed"));
        out->size = (size_t)cJSON_GetNumberValue(cJSON_GetObjectItemCaseSensitive(p, "size"));
        found = true;
    }
    cJSON_Delete(o);
    return found;
}

static bool send_bytes(httpd_req_t *req, const void *data, size_t size)
{
    for (const char *from = data; size;) {
        const int n = httpd_send(req, from, size);
        if (n <= 0) return false;
        from += n, size -= (size_t)n;
    }
    return true;
}

typedef struct { tinfl_decompressor unpacker; uint8_t packed[PIECE], window[TINFL_LZ_DICT_SIZE]; } work_t;

// Unpacks the program while it is sent: Windows' own tools could not do it
static bool send_program(httpd_req_t *req, const program_t *p, work_t *w)
{
    char head[128];
    snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %u\r\n\r\n", (unsigned)p->size);
    if (!send_bytes(req, head, strlen(head))) return false;
    size_t read = 0, have = 0, used = 0, at = 0, sent = 0; // `at` goes round in the window
    tinfl_init(&w->unpacker);
    for (tinfl_status status = TINFL_STATUS_NEEDS_MORE_INPUT; status != TINFL_STATUS_DONE;) {
        if (status == TINFL_STATUS_NEEDS_MORE_INPUT) {
            used = 0, have = p->packed - read < PIECE ? p->packed - read : PIECE;
            if (!have || esp_partition_read(partition, p->at + read, w->packed, have) != ESP_OK) return false;
            read += have;
        }
        size_t in = have - used, out = sizeof(w->window) - at; // it has to be all of the rest
        status = tinfl_decompress(&w->unpacker, w->packed + used, &in, w->window, w->window + at, &out, TINFL_FLAG_HAS_MORE_INPUT);
        if (status < TINFL_STATUS_DONE || sent + out > p->size || !send_bytes(req, w->window + at, out)) return false;
        used += in, sent += out, at = (at + out) % sizeof(w->window);
    }
    return sent == p->size;
}

static esp_err_t on_get(httpd_req_t *req)
{
    task = xTaskGetCurrentTaskHandle();
    if (!strcmp(req->uri, "/") && list) return httpd_resp_set_type(req, "application/json"), httpd_resp_sendstr(req, list);
    program_t p;
    if (!find_program(req->uri + 1, &p)) return httpd_resp_send_404(req);
    work_t *const w = heap_caps_malloc(sizeof(*w), MALLOC_CAP_SPIRAM);
    if (!w) return httpd_resp_send_500(req);
    const bool good = send_program(req, &p, w);
    free(w);
    ESP_LOGI(TAG, "%s: %s", req->uri + 1, good ? "handed out" : "broken off");
    return good ? ESP_OK : ESP_FAIL; // ends the connection, so the computer notices that something is missing
}

void programs_start(void)
{
    static httpd_handle_t server;
    if (server) return;
    if (!list) load_list();
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = PORT;
    ++config.ctrl_port;               // the panel's main server has the usual one
    config.task_priority = 2;         // everything else comes first
    config.task_caps |= MALLOC_CAP_DMA; // it reads flash, and not all internal memory can hold a stack meanwhile
    config.max_open_sockets = 2;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;
    esp_err_t err = httpd_start(&server, &config);
    if (err == ESP_OK) err = httpd_register_uri_handler(server, &(httpd_uri_t){.uri = "/*", .method = HTTP_GET, .handler = on_get});
    ESP_LOGI(TAG, "%s: %s", list ? "Ready for new computers" : "There are no reporters to hand out", esp_err_to_name(err));
}
