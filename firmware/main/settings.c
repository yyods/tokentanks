#include "settings.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

static const char *TAG = "settings";

#define FIRST_NIGHT {46, 14, 6} // from 23:00 until 07:00, step 6
static SemaphoreHandle_t mutex; // guards the settings
static SemaphoreHandle_t noise; // and this one the source of random numbers
static settings_t settings = {.zone = "Etc/UTC", .rule = "UTC0", .night = FIRST_NIGHT};
static settings_t in_flash;
static char secret[SECRET], secret_in_flash[SECRET]; // not in settings_t, because so many copies of that are made
static settings_t set_aside;    // debug: the real ones, while a test with made-up accounts is running
static char secret_aside[SECRET];
static bool sandbox;

#define LOCKED(...) do { xSemaphoreTake(mutex, portMAX_DELAY); __VA_ARGS__; xSemaphoreGive(mutex); } while (0)

void strong_random_begin(void)
{
    xSemaphoreTake(noise, portMAX_DELAY);
    bootloader_random_enable();
}

void strong_random_end(void)
{
    bootloader_random_disable();
    xSemaphoreGive(noise);
}

static void make_random(char *out, int length, const char *letters)
{
    strong_random_begin();
    for (int i = 0; i < length; ++i) out[i] = letters[esp_random() % strlen(letters)];
    strong_random_end();
    out[length] = '\0';
}

static void make_key(void) { make_random(settings.key, 32, "0123456789abcdef"); }

static void use_zone(void)
{
    setenv("TZ", settings.rule, 1);
    tzset();
}

static void load(nvs_handle_t nvs, const char *name, char *out, size_t size)
{
    if (nvs_get_str(nvs, name, out, &size) != ESP_OK) out[0] = '\0';
}

void settings_load(void)
{
    mutex = xSemaphoreCreateMutex();
    noise = xSemaphoreCreateMutex();
    assert(mutex && noise);
    nvs_handle_t nvs;
    if (nvs_open("panel", NVS_READONLY, &nvs) == ESP_OK) {
        char zone[sizeof(settings.zone) + sizeof(settings.rule)]; // both in one, so that they always belong together
        load(nvs, "pin", settings.pin, sizeof(settings.pin));
        load(nvs, "key", settings.key, sizeof(settings.key));
        load(nvs, "zone", zone, sizeof(zone));
        char *const rule = strrchr(zone, ' ');
        if (rule) *rule = '\0', strlcpy(settings.zone, zone, sizeof(settings.zone)), strlcpy(settings.rule, rule + 1, sizeof(settings.rule));
        night_t night = {0};
        if (nvs_get_blob(nvs, "night", &night, &(size_t){sizeof(night)}) == ESP_OK && night_is_good(&night)) settings.night = night;
        static whereabouts_t there;
        size_t size = sizeof(there);
        if (nvs_get_blob(nvs, "server", &there, &size) == ESP_OK && size == sizeof(there)) settings.server = there;
        load(nvs, "secret", secret, sizeof(secret));
        nvs_close(nvs);
        in_flash = settings;
        strcpy(secret_in_flash, secret);
    }
    if (!settings.pin[0]) make_random(settings.pin, sizeof(settings.pin) - 1, "0123456789");
    if (!settings.key[0]) make_key();
    use_zone();
}

bool settings_found(void) { return in_flash.pin[0] && in_flash.key[0]; }

void settings_save(void)
{
    static int64_t again;
    static char secret_now[SECRET];
    settings_t now;
    bool made_up;
    LOCKED(now = settings; strcpy(secret_now, secret); made_up = sandbox);
    if (made_up || (!memcmp(&now, &in_flash, sizeof(now)) && !strcmp(secret_now, secret_in_flash)) || esp_timer_get_time() < again) return;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("panel", NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        char zone[sizeof(now.zone) + sizeof(now.rule)];
        snprintf(zone, sizeof(zone), "%s %s", now.zone, now.rule);
        if (strcmp(now.pin, in_flash.pin)) err = nvs_set_str(nvs, "pin", now.pin);
        if (err == ESP_OK && strcmp(now.key, in_flash.key)) err = nvs_set_str(nvs, "key", now.key);
        if (err == ESP_OK && (strcmp(now.zone, in_flash.zone) || strcmp(now.rule, in_flash.rule))) err = nvs_set_str(nvs, "zone", zone);
        if (err == ESP_OK && memcmp(&now.night, &in_flash.night, sizeof(now.night))) err = nvs_set_blob(nvs, "night", &now.night, sizeof(now.night));
        if (err == ESP_OK && memcmp(&now.server, &in_flash.server, sizeof(now.server))) err = nvs_set_blob(nvs, "server", &now.server, sizeof(now.server));
        if (err == ESP_OK && strcmp(secret_now, secret_in_flash)) err = nvs_set_str(nvs, "secret", secret_now);
        if (err == ESP_OK) err = nvs_commit(nvs);
        nvs_close(nvs);
    }
    if (err == ESP_OK) in_flash = now, strcpy(secret_in_flash, secret_now);
    else again = esp_timer_get_time() + 60000000;
    ESP_LOGI(TAG, "Saved: %s", esp_err_to_name(err));
}

void settings_get(settings_t *out) { LOCKED(*out = settings); }

void settings_new_key(void) { LOCKED(make_key()); }

void settings_set_zone(const char *zone, const char *rule)
{
    LOCKED(memset(settings.zone, 0, sizeof(settings.zone)); // all of it, so that two of them can be compared
           memset(settings.rule, 0, sizeof(settings.rule));
           strlcpy(settings.zone, zone, sizeof(settings.zone));
           strlcpy(settings.rule, rule, sizeof(settings.rule));
           use_zone());
}

void settings_set_night(night_t change) { LOCKED(settings.night = night_after(settings.night, change)); }

void settings_set_server(const whereabouts_t *there) { LOCKED(settings.server = *there); }

bool settings_secret(char out[SECRET])
{
    LOCKED(strcpy(out, secret));
    return out[0];
}

void settings_set_secret(const char *new_one) { LOCKED(strlcpy(secret, new_one, sizeof(secret))); }

void settings_sandbox(bool on)
{
    LOCKED(if (on && !sandbox) set_aside = settings, strcpy(settings.pin, "123456"), settings.night = (night_t)FIRST_NIGHT,
                               settings.server = (whereabouts_t){0}, strcpy(secret_aside, secret), secret[0] = '\0',
                               strcpy(settings.zone, "Asia/Bangkok"), strcpy(settings.rule, "<+07>-7"), use_zone();
           if (!on && sandbox) settings = set_aside, strcpy(secret, secret_aside), use_zone();
           sandbox = on);
}

const char *settings_command(const char *line)
{
    if (!strcmp(line, "pin")) {
        settings_t now;
        settings_get(&now);
        printf("@%s\n", now.pin);
        return "ok";
    }
    if (strncmp(line, "key ", 4)) return NULL;
    const char *const wanted = line + 4;
    if (strlen(wanted) < 16 || strlen(wanted) >= sizeof(settings.key)) return "error a key has 16 to 64 characters";
    LOCKED(memset(settings.key, 0, sizeof(settings.key)); strcpy(settings.key, wanted));
    return "ok";
}
