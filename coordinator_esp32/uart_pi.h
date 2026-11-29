// =============================================================
// uart_pi.h  -  UART bridge between Coordinator and PC/Pi
// UART0: GPIO3 (RX), GPIO1 (TX) qua mach nap CH340
// Baud: 115200, 8N1
// =============================================================
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "protocol.h"
#include "robot_registry.h"

#define UART_PI_PORT    0       // Dung UART0 noi thang mach nap CH340
#define UART_PI_RX_PIN  3
#define UART_PI_TX_PIN  1
#define UART_PI_BAUD    115200

void uart_pi_init(void);
uint16_t uart_pi_readline(char *buf, uint16_t max_len, uint32_t timeout_ms);
bool uart_pi_parse(const char *buf, uint16_t len, PiCommand *out_cmd);
bool uart_pi_enqueue_response(const PiResponse *resp);
void uart_pi_write_response(const PiResponse *resp);
void uart_pi_send_ack(uint16_t seq, const char *status_str);
void uart_pi_send_ping_ack(uint16_t seq, const char *status_str,
                           uint8_t target_robot_id, const RosterSummary *roster);
void uart_pi_send_robot_status(uint8_t robot_id, const char *status_str,
                               const char *position, uint8_t battery, int8_t rssi_dbm = 0);
void uart_pi_send_fault(const char *message, int robot_id);
void uart_pi_send_system_info(const RosterSummary *roster, uint32_t free_heap);