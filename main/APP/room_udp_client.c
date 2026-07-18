#include "room_udp_client.h"
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "cJSON.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "room_config.h"
#include "room_state.h"

#define RX_BUFFER_SIZE 1024

static const char *TAG = "room_udp";
static char s_device_id[32];

static void make_message_id(char *buffer, size_t size, const char *prefix)
{
    static uint32_t sequence;
    snprintf(buffer, size, "%s-%06lu", prefix, (unsigned long)++sequence);
}

static void send_json(int sock, const struct sockaddr_in *destination, cJSON *root)
{
    char *json = cJSON_PrintUnformatted(root);
    if (json != NULL) {
        sendto(sock, json, strlen(json), 0, (const struct sockaddr *)destination,
               sizeof(*destination));
        cJSON_free(json);
    }
}

static cJSON *new_envelope(const char *type)
{
    char msg_id[32];
    cJSON *root = cJSON_CreateObject();
    make_message_id(msg_id, sizeof(msg_id), "S3");
    cJSON_AddNumberToObject(root, "version", 1);
    cJSON_AddStringToObject(root, "msg_id", msg_id);
    cJSON_AddStringToObject(root, "type", type);
    cJSON_AddStringToObject(root, "device_id", s_device_id);
    cJSON_AddStringToObject(root, "role", "ROOM_CONTROLLER");
    cJSON_AddStringToObject(root, "bed_id", "");
    cJSON_AddNumberToObject(root, "timestamp", (double)(esp_timer_get_time() / 1000000));
    cJSON_AddNumberToObject(root, "revision", 0);
    return root;
}

static void send_presence(int sock, const char *type, const struct sockaddr_in *destination)
{
    cJSON *root = new_envelope(type);
    cJSON *payload = cJSON_AddObjectToObject(root, "payload");
    cJSON *capabilities = cJSON_AddArrayToObject(payload, "capabilities");
    cJSON_AddStringToObject(payload, "firmware", "S3_ROOM_CTRL");
    cJSON_AddNumberToObject(payload, "listen_port", ROOM_CTRL_LISTEN_PORT);
    cJSON_AddItemToArray(capabilities, cJSON_CreateString("LIGHT"));
    cJSON_AddItemToArray(capabilities, cJSON_CreateString("AC_POWER"));
    cJSON_AddItemToArray(capabilities, cJSON_CreateString("AC_FAN"));
    send_json(sock, destination, root);
    ESP_LOGI(TAG, "%s sent", type);
    cJSON_Delete(root);
}

static void send_ack(int sock, const struct sockaddr_in *destination, const char *event_msg_id)
{
    cJSON *root = new_envelope("ACK");
    cJSON *payload = cJSON_AddObjectToObject(root, "payload");
    cJSON_AddStringToObject(payload, "ack_msg_id", event_msg_id == NULL ? "" : event_msg_id);
    cJSON_AddStringToObject(payload, "status", "RECEIVED");
    send_json(sock, destination, root);
    cJSON_Delete(root);
}

static void send_room_status(int sock, const struct sockaddr_in *destination)
{
    room_state_snapshot_t state;
    cJSON *root = new_envelope("ROOM_STATUS");
    cJSON *payload = cJSON_AddObjectToObject(root, "payload");
    room_state_get(&state);
    cJSON_AddStringToObject(payload, "light", state.light_on ? "ON" : "OFF");
    cJSON_AddStringToObject(payload, "ac_power", state.ac_power_on ? "ON" : "OFF");
    cJSON_AddNumberToObject(payload, "fan_level", state.fan_level);
    send_json(sock, destination, root);
    cJSON_Delete(root);
}

static bool handle_room_event(const char *json, bool *is_room_event)
{
    cJSON *root = cJSON_Parse(json);
    cJSON *type = root == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(root, "type");
    cJSON *payload = root == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(root, "payload");
    cJSON *device = cJSON_IsObject(payload) ? cJSON_GetObjectItemCaseSensitive(payload, "device") : NULL;
    cJSON *state = cJSON_IsObject(payload) ? cJSON_GetObjectItemCaseSensitive(payload, "state") : NULL;
    bool applied = false;

    *is_room_event = false;

    if (!cJSON_IsString(type) || strcmp(type->valuestring, "ROOM_EVENT") != 0) {
        cJSON_Delete(root);
        return false;
    }
    *is_room_event = true;
    if (!cJSON_IsString(device) || !cJSON_IsString(state)) {
        ESP_LOGW(TAG, "Ignoring malformed ROOM_EVENT");
    } else if (strcmp(device->valuestring, "TV") == 0) {
        ESP_LOGI(TAG, "Ignoring TV event: %s", state->valuestring);
    } else {
        applied = room_state_apply_event(device->valuestring, state->valuestring);
        if (!applied) {
            ESP_LOGW(TAG, "Ignoring unsupported ROOM_EVENT %s=%s",
                     device->valuestring, state->valuestring);
        }
    }
    cJSON_Delete(root);
    return applied;
}

static void get_message_id(const char *json, char *buffer, size_t size)
{
    cJSON *root = cJSON_Parse(json);
    cJSON *msg_id = root == NULL ? NULL : cJSON_GetObjectItemCaseSensitive(root, "msg_id");
    if (cJSON_IsString(msg_id)) {
        strncpy(buffer, msg_id->valuestring, size - 1);
        buffer[size - 1] = '\0';
    } else {
        buffer[0] = '\0';
    }
    cJSON_Delete(root);
}

static void room_udp_task(void *argument)
{
    int sock;
    int broadcast = 1;
    int64_t last_heartbeat_us = 0;
    char rx[RX_BUFFER_SIZE];
    char event_msg_id[48];
    uint8_t mac[6];
    struct sockaddr_in broadcast_server = {
        .sin_family = AF_INET,
        .sin_port = htons(ROOM_CTRL_SERVER_PORT),
    };
    struct sockaddr_in local = {
        .sin_family = AF_INET,
        .sin_port = htons(ROOM_CTRL_LISTEN_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };

    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    snprintf(s_device_id, sizeof(s_device_id), "ROOM_CTRL_S3_%02X%02X%02X", mac[3], mac[4], mac[5]);
    room_state_init();
    inet_pton(AF_INET, ROOM_CTRL_DISCOVERY_IP, &broadcast_server.sin_addr);

    sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0 || bind(sock, (struct sockaddr *)&local, sizeof(local)) < 0) {
        ESP_LOGE(TAG, "UDP bind failed");
        if (sock >= 0) {
            closesocket(sock);
        }
        vTaskDelete(NULL);
        return;
    }
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast));
    ESP_LOGI(TAG, "id=%s, listening UDP %d", s_device_id, ROOM_CTRL_LISTEN_PORT);
    send_presence(sock, "DEVICE_HELLO", &broadcast_server);

    while (true) {
        struct timeval timeout = {.tv_sec = 0, .tv_usec = 200000};
        struct sockaddr_in source = {0};
        socklen_t source_len = sizeof(source);
        int len;
        int64_t now = esp_timer_get_time();

        if (now - last_heartbeat_us >= ROOM_CTRL_HEARTBEAT_MS * 1000LL) {
            send_presence(sock, "HEARTBEAT", &broadcast_server);
            last_heartbeat_us = now;
        }
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        len = recvfrom(sock, rx, sizeof(rx) - 1, 0, (struct sockaddr *)&source, &source_len);
        if (len > 0) {
            bool is_room_event;

            rx[len] = '\0';
            get_message_id(rx, event_msg_id, sizeof(event_msg_id));
            if (handle_room_event(rx, &is_room_event)) {
                send_room_status(sock, &source);
            }
            if (is_room_event) {
                send_ack(sock, &source, event_msg_id);
            }
        }
    }
}

void room_udp_client_start(void)
{
    xTaskCreate(room_udp_task, "room_udp", 6144, NULL, 5, NULL);
}
