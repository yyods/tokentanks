#pragma once
// Stands in for the parts of ESP-IDF that accounts.c, settings.c and update.c need, so that tests can run them on a computer.
// The other headers in this folder only lead here.
#include <assert.h>
#include <dirent.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef int esp_err_t;
enum { ESP_OK, ESP_FAIL = -1, ESP_ERR_NVS_NOT_FOUND = 0x1102, ESP_ERR_NVS_INVALID_LENGTH = 0x110C };
static inline const char *esp_err_to_name(esp_err_t err) { return err ? "an error" : "ESP_OK"; }
#define ESP_LOGI(tag, ...) ((void)(tag), (void)sizeof(printf(__VA_ARGS__)))
#define ESP_LOGW ESP_LOGI
#define ESP_LOGE ESP_LOGI

int64_t esp_timer_get_time(void);
uint32_t esp_random(void);
static inline void bootloader_random_enable(void) {}
static inline void bootloader_random_disable(void) {}
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_calloc(n, size, where) calloc(n, size)
#define heap_caps_malloc(size, where) malloc(size)

typedef int SemaphoreHandle_t; // one task
#define portMAX_DELAY 0
#define xSemaphoreCreateMutex() 1
#define xSemaphoreTake(mutex, time) ((void)(mutex))
#define xSemaphoreGive(mutex) ((void)(mutex))
#ifndef vTaskDelay
#define vTaskDelay(ticks) ((void)(ticks))
#endif
#define pdMS_TO_TICKS(ms) (ms)

typedef struct { const char *base_path, *partition_label; bool format_if_mount_failed; } esp_vfs_littlefs_conf_t;
static int formats;             // so often, the file system for the readings was allowed to begin anew
static inline esp_err_t esp_vfs_littlefs_register(const esp_vfs_littlefs_conf_t *how) { formats += how->format_if_mount_failed; return ESP_FAIL; } // no charts here

typedef int nvs_handle_t;
enum { NVS_READONLY, NVS_READWRITE };
esp_err_t nvs_open(const char *space, int mode, nvs_handle_t *out);
esp_err_t nvs_get_blob(nvs_handle_t nvs, const char *key, void *out, size_t *size);
esp_err_t nvs_set_blob(nvs_handle_t nvs, const char *key, const void *in, size_t size);
esp_err_t nvs_get_str(nvs_handle_t nvs, const char *key, char *out, size_t *size);
esp_err_t nvs_set_str(nvs_handle_t nvs, const char *key, const char *in);
esp_err_t nvs_commit(nvs_handle_t nvs);
void nvs_close(nvs_handle_t nvs);

// What only update.c needs
#define RTC_NOINIT_ATTR
#define MALLOC_CAP_INTERNAL 0
#define ESP_ERROR_CHECK(x) assert((x) == ESP_OK)
typedef struct { char version[32]; } esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
typedef enum { ESP_RST_POWERON = 1, ESP_RST_SW = 3, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT } esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason(void);
__attribute__((noreturn)) void esp_restart(void);
esp_err_t esp_register_shutdown_handler(void (*handler)(void));
__attribute__((noreturn)) void esp_system_abort(const char *why);
typedef void (*esp_timer_handle_t)(void *);
typedef struct { void (*callback)(void *); const char *name; } esp_timer_create_args_t;
esp_err_t esp_timer_create(const esp_timer_create_args_t *how, esp_timer_handle_t *timer);
esp_err_t esp_timer_start_once(esp_timer_handle_t timer, uint64_t after);
typedef struct { int type, subtype; size_t size; } esp_partition_t;
enum { ESP_PARTITION_TYPE_APP, ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA = 0, ESP_PARTITION_SUBTYPE_APP_OTA_MIN = 0x10 };
typedef struct { uint32_t ota_seq; uint8_t seq_label[20]; uint32_t ota_state, crc; } esp_ota_select_entry_t;
const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label);
esp_err_t esp_partition_read(const esp_partition_t *p, size_t at, void *to, size_t size);
esp_err_t esp_partition_write(const esp_partition_t *p, size_t at, const void *from, size_t size);
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t size);
typedef enum { ESP_OTA_IMG_NEW, ESP_OTA_IMG_PENDING_VERIFY, ESP_OTA_IMG_VALID, ESP_OTA_IMG_INVALID, ESP_OTA_IMG_ABORTED } esp_ota_img_states_t;
const esp_partition_t *esp_ota_get_running_partition(void);
const esp_partition_t *esp_ota_get_boot_partition(void);
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *from);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *p, esp_ota_img_states_t *state);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *p, esp_app_desc_t *d);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);
esp_err_t nvs_flash_init(void);
typedef struct lv_display_t lv_display_t;
