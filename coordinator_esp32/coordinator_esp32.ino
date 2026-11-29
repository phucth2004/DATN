// =============================================================
// coordinator_esp32.ino
// Three Men's Morris  -  ESP32 Coordinator Firmware
// Board: ESP32-CAM (via CH340 UART0)
// =============================================================

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/event_groups.h>
#include <esp_system.h>

#include "protocol.h"
#include "espnow_protocol.h"
#include "robot_registry.h"
#include "uart_pi.h"
#include "espnow_robot.h"
#include "cmd_handler.h"

// Chan toan bo Serial debug ra UART0 de khong lam nhieu khung JSON voi PC/Pi
#undef Serial
#define Serial if(0) Serial0

// ─── Shared RTOS primitives ───────────────────────────────────
QueueHandle_t      xCmdQueue;       // PiCommand
QueueHandle_t      xTxQueue;        // PiResponse
QueueHandle_t      xRobotRxQueue;   // RobotStatusPacket
EventGroupHandle_t xRobotAckEvent;  // bits 0-5 = robots 1-6

// ─── Pin defines ─────────────────────────────────────────────
#define PIN_LED   33          // LED do tren ESP32-CAM (active LOW)

// ─── Heartbeat interval ──────────────────────────────────────
#define HEARTBEAT_INTERVAL_MS 5000

// ─── Task stacks (Arduino-ESP32 tinh theo BYTE) ──────────────
#define STACK_UART_RX      6144
#define STACK_UART_TX      3072
#define STACK_CMD_HANDLER  8192
#define STACK_ROBOT_STATUS 6144
#define STACK_HEARTBEAT    4096

// =============================================================
// Task: uart_rx_task
// =============================================================
static void task_uart_rx(void *param) {
    char linebuf[PROTO_MAX_BYTES];
    PiCommand cmd;
    for (;;) {
        uint16_t n = uart_pi_readline(linebuf, sizeof(linebuf), 100);
        if (n == 0) continue;

        bool ok = uart_pi_parse(linebuf, n, &cmd);
        if (!ok) {
            uart_pi_send_fault("malformed_packet", -1);
            continue;
        }

        if (xQueueSend(xCmdQueue, &cmd, pdMS_TO_TICKS(200)) != pdTRUE) {
            uart_pi_send_fault("cmd_queue_full", -1);
        }
    }
}

// =============================================================
// Task: uart_tx_task
// =============================================================
static void task_uart_tx(void *param) {
    PiResponse resp;
    for (;;) {
        if (xQueueReceive(xTxQueue, &resp, portMAX_DELAY) == pdTRUE) {
            uart_pi_write_response(&resp);
        }
    }
}

// =============================================================
// Task: cmd_handler_task
// =============================================================
static void task_cmd_handler(void *param) {
    PiCommand cmd;
    for (;;) {
        if (xQueueReceive(xCmdQueue, &cmd, portMAX_DELAY) == pdTRUE) {
            cmd_handle(&cmd);
        }
    }
}

// =============================================================
// Task: robot_status_task
// =============================================================
static void task_robot_status(void *param) {
    RobotStatusPacket pkt;
    for (;;) {
        if (xQueueReceive(xRobotRxQueue, &pkt, portMAX_DELAY) != pdTRUE) continue;

        robot_registry_update(&pkt);
        RobotInfo *ri = robot_registry_get(pkt.robot_id);
        if (!ri) continue;

        const char *state_str = robot_state_str(ri->state);
        char pos[8];
        snprintf(pos, sizeof(pos), "%d", pkt.wp_index);

        if (pkt.status == ROBOT_STATUS_REACHED ||
            pkt.status == ROBOT_STATUS_ARRIVED ||
            pkt.status == ROBOT_STATUS_PONG) {
            xEventGroupSetBits(xRobotAckEvent, ROBOT_ACK_BIT(pkt.robot_id));
        } else if (pkt.status == ROBOT_STATUS_ERROR) {
            xEventGroupSetBits(xRobotAckEvent, ROBOT_ERR_BIT(pkt.robot_id));
            char msg[64];
            snprintf(msg, sizeof(msg), "robot_%d_error_code_%d",
                     pkt.robot_id, pkt.error_code);
            uart_pi_send_fault(msg, pkt.robot_id);
        }

        uart_pi_send_robot_status(pkt.robot_id, state_str, pos,
                                  pkt.battery_pct, pkt.rssi_dbm);
    }
}

// =============================================================
// Task: heartbeat_task
// =============================================================
static void task_heartbeat(void *param) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(HEARTBEAT_INTERVAL_MS));

        uint32_t now = (uint32_t)millis();
        for (int i = 1; i <= MAX_ROBOTS; i++) {
            RobotInfo *ri = robot_registry_get(i);
            if (!ri) continue;
            if (ri->state != RSTATE_OFFLINE && (uint32_t)(now - ri->last_seen_ms) > 5000) {
                espnow_ping(i);
            }
        }

        uint8_t newly_offline[MAX_ROBOTS] = {0};
        uint8_t offline_cnt = robot_registry_check_timeouts(ROBOT_OFFLINE_TIMEOUT_MS, newly_offline);
        for (uint8_t k = 0; k < offline_cnt; k++) {
            uint8_t rid = newly_offline[k];
            uart_pi_send_robot_status(rid, "offline", "UNKNOWN", 0, 0);
        }

        RosterSummary roster;
        robot_registry_get_roster(&roster);
        uart_pi_send_system_info(&roster, esp_get_free_heap_size());
        digitalWrite(PIN_LED, !digitalRead(PIN_LED)); // heartbeat blink
    }
}

// =============================================================
// setup()
// =============================================================
void setup() {
    delay(300);
    pinMode(PIN_LED, OUTPUT);
    digitalWrite(PIN_LED, HIGH);

    xCmdQueue      = xQueueCreate(8,  sizeof(PiCommand));
    xTxQueue       = xQueueCreate(32, sizeof(PiResponse));
    xRobotRxQueue  = xQueueCreate(32, sizeof(RobotStatusPacket));
    xRobotAckEvent = xEventGroupCreate();

    if (!xCmdQueue || !xTxQueue || !xRobotRxQueue || !xRobotAckEvent) {
        for(;;) vTaskDelay(1000);
    }

    robot_registry_init();
    uart_pi_init();
    espnow_robot_init();

    xTaskCreatePinnedToCore(task_uart_rx,     "uart_rx",    STACK_UART_RX,
                            NULL, 4, NULL, 0);
    xTaskCreatePinnedToCore(task_uart_tx,     "uart_tx",    STACK_UART_TX,
                            NULL, 5, NULL, 0);
    xTaskCreatePinnedToCore(task_cmd_handler, "cmd_hdlr",   STACK_CMD_HANDLER,
                            NULL, 3, NULL, 1);
    xTaskCreatePinnedToCore(task_robot_status,"robot_stat", STACK_ROBOT_STATUS,
                            NULL, 2, NULL, 1);
    xTaskCreatePinnedToCore(task_heartbeat,   "heartbeat",  STACK_HEARTBEAT,
                            NULL, 1, NULL, 0);

    digitalWrite(PIN_LED, LOW);
}

// =============================================================
// loop()
// =============================================================
void loop() {
    vTaskDelay(pdMS_TO_TICKS(1000));
}