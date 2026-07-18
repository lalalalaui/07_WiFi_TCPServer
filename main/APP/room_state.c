#include "room_state.h"
#include <string.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "room_config.h"

#define SERVO_FREQ_HZ              50
#define SERVO_RESOLUTION            LEDC_TIMER_14_BIT
#define SERVO_PERIOD_US             (1000000 / SERVO_FREQ_HZ)
#define SERVO_MIN_PULSE_US          500
#define SERVO_MAX_PULSE_US          2500

static const char *TAG = "room_state";
static bool s_light_on;
static bool s_ac_power_on;
static uint8_t s_fan_level = 1;

static void servo_set_angle(uint8_t angle)
{
    uint32_t pulse_us = SERVO_MIN_PULSE_US +
        ((SERVO_MAX_PULSE_US - SERVO_MIN_PULSE_US) * angle) / 180;
    uint32_t duty = (pulse_us * (1U << SERVO_RESOLUTION)) / SERVO_PERIOD_US;
    ESP_ERROR_CHECK(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty));
    ESP_ERROR_CHECK(ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0));
}

static void room_set_light(bool on)
{
    gpio_set_level(ROOM_CTRL_LIGHT_GPIO,
                   on ? ROOM_CTRL_LIGHT_ACTIVE_LEVEL : !ROOM_CTRL_LIGHT_ACTIVE_LEVEL);
    s_light_on = on;
    ESP_LOGI(TAG, "LIGHT %s", on ? "ON" : "OFF");
}

static void room_set_ac_power(bool on)
{
    gpio_set_level(ROOM_CTRL_AC_POWER_GPIO, on ? 1 : 0);
    s_ac_power_on = on;
    ESP_LOGI(TAG, "AC %s", on ? "ON" : "OFF");
}

static void room_set_fan_level(uint8_t level)
{
    s_fan_level = level < 1 ? 1 : (level > 3 ? 3 : level);
    if (s_fan_level == 1) {
        servo_set_angle(45);
    } else if (s_fan_level == 2) {
        servo_set_angle(90);
    } else {
        servo_set_angle(135);
    }
    ESP_LOGI(TAG, "AC fan level=%u", s_fan_level);
}

void room_state_init(void)
{
    const gpio_config_t output = {
        .pin_bit_mask = (1ULL << ROOM_CTRL_LIGHT_GPIO) |
                        (1ULL << ROOM_CTRL_AC_POWER_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = SERVO_RESOLUTION,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = SERVO_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    const ledc_channel_config_t channel = {
        .gpio_num = ROOM_CTRL_AC_FAN_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };

    ESP_ERROR_CHECK(gpio_config(&output));
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
    room_set_light(false);
    room_set_ac_power(false);
    room_set_fan_level(1);
}

bool room_state_apply_event(const char *device, const char *state)
{
    if (device == NULL || state == NULL) {
        return false;
    }
    if (strcmp(device, "LIGHT") == 0) {
        if (strcmp(state, "ON") == 0) {
            room_set_light(true);
        } else if (strcmp(state, "OFF") == 0) {
            room_set_light(false);
        } else {
            return false;
        }
        return true;
    }
    if (strcmp(device, "AC") != 0) {
        return false;
    }
    if (strcmp(state, "ON") == 0) {
        room_set_ac_power(true);
    } else if (strcmp(state, "OFF") == 0) {
        room_set_ac_power(false);
    } else if (strcmp(state, "TEMP_UP") == 0) {
        room_set_fan_level(s_fan_level - 1);
    } else if (strcmp(state, "TEMP_DOWN") == 0) {
        room_set_fan_level(s_fan_level + 1);
    } else {
        return false;
    }
    return true;
}

void room_state_get(room_state_snapshot_t *snapshot)
{
    snapshot->light_on = s_light_on;
    snapshot->ac_power_on = s_ac_power_on;
    snapshot->fan_level = s_fan_level;
}
