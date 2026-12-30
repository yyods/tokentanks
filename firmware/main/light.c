#include "light.h"

#include <stdio.h>

#include "accounts.h"
#include "bsp/esp-bsp.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "home_screen.h"
#include "settings.h"
#include "touch.h"

// What the lamps get for each step, of 1023. Each one has about 5/3 of the light of the one before, which looks like an even stair.
// The first power that gives any light differs from board to board. Here it is taken as 12, so the lowest steps can be dark (BOARD.md)
static const int powers[LIGHT_STEPS + 1] = {0, 22, 29, 40, 59, 90, 142, 229, 375, 618, 1023};

static SemaphoreHandle_t mutex; // guards all of this, and the PWM: two tasks must not set it at the same time (ledc.h)
static int step, power;         // now
static bool paused;
static int shown;               // this step counts instead of the rule,
static int64_t shown_until;     // until then, by esp_timer_get_time()

#define LOCKED(...) do { xSemaphoreTake(mutex, portMAX_DELAY); __VA_ARGS__; xSemaphoreGive(mutex); } while (0)

// The board package's own function knows only whole percents, and writes a line into the log each time
static void set(int wanted)
{
    if (wanted == power) return;
    power = wanted;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH, power);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, CONFIG_BSP_DISPLAY_BRIGHTNESS_LEDC_CH);
}

static void look(lv_timer_t *unused)
{
    settings_t settings;
    touch_status_t touch;
    settings_get(&settings);
    touch_get_status(&touch);
    const int64_t running = esp_timer_get_time(), touched = LV_MAX(touch.by_hand, touch.lifted);
    const int wanted = light_of(&settings.night, panel_time(), running / 1000000, touched / 1000000, !home_screen_is_open());
    LOCKED(const bool show = running < shown_until;
           step = show ? shown : wanted;
           if (!paused) set(show ? powers[step] : fade(power, powers[step])));
}

void light_start(void)
{
    mutex = xSemaphoreCreateMutex();
    assert(mutex);
    lv_timer_create(look, 20, NULL);
}

void light_show(int step_, int seconds) { LOCKED(shown = step_; shown_until = esp_timer_get_time() + seconds * 1000000LL); }

void light_pause(bool on) { LOCKED(paused = on; if (on) set(0)); }

void light_tell(char *out, size_t size) { LOCKED(snprintf(out, size, "step %d of %d, power %d of 1023", step, LIGHT_STEPS, power)); }
