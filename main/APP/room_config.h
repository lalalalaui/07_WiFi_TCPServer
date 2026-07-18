#pragma once

#include "driver/gpio.h"

#define ROOM_CTRL_SERVER_PORT      33400
#define ROOM_CTRL_LISTEN_PORT      33401
#define ROOM_CTRL_DISCOVERY_IP     "255.255.255.255"

#define ROOM_CTRL_HEARTBEAT_MS     5000

/* Local phone-test wiring. The board LED is on GPIO1 and active-low.
 * Switch this back to GPIO2 with active level 1 for the external room lamp. */
#define ROOM_CTRL_LIGHT_GPIO       GPIO_NUM_1
#define ROOM_CTRL_LIGHT_ACTIVE_LEVEL 0
#define ROOM_CTRL_AC_POWER_GPIO    GPIO_NUM_4
#define ROOM_CTRL_AC_FAN_GPIO      GPIO_NUM_5
