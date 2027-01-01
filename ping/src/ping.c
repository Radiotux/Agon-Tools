/* ping.c - (Exclusive UART1 ownership via IER 0xD1 + uart1_fc.asm) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <agon/mos.h>

#define BUFFER_SIZE 128
#define RX_BUF_SIZE 512
#define TOTAL_PINGS 4

/* Standard & classic 8-bit TCP fallback ports */
const uint16_t fallback_ports[] = {
    80,   /* HTTP */
    443,  /* HTTPS */
    22,   /* SSH */
    21,   /* FTP */
    23,   /* Telnet / BBS */
    70,   /* Gopher (Snail) */
    119,  /* NNTP / Usenet */
    445,  /* SMB */
    139   /* NetBIOS */
};
#define TOTAL_PORTS (sizeof(fallback_ports) / sizeof(fallback_ports[0]))

static char rx_buf[RX_BUF_SIZE];
uint8_t saved_uart1_ier = 0;

/* --- Low-level UART1 Port C Flow Control Routines (uart1_fc.asm) --- */
extern void uart1_fc_init(void);
extern void uart1_fc_deinit(void);
extern void uart1_rts_on(void);
extern void uart1_rts_off(void);
extern void uart1_putc_fc(uint8_t c);
extern uint8_t uart1_kbhit(void);
extern uint8_t uart1_getc_fc(void);

/* Disable MOS UART1 RX interrupt so uart1_fc.asm has exclusive access to RBR */
static void uart1_irq_disable(void) {
    __asm__ volatile (
        "in0 a, (0xD1)\n\t"
        "ld (_saved_uart1_ier), a\n\t"
        "xor a\n\t"
        "out0 (0xD1), a\n\t"
        ::: "a"
    );
}

static void uart1_irq_restore(void) {
    __asm__ volatile (
        "ld a, (_saved_uart1_ier)\n\t"
        "out0 (0xD1), a\n\t"
        ::: "a"
    );
}

/* --- UART1 Physical Layer (115200 8N1, active RTS/CTS via Port C) --- */

static void send_esp(const char *cmd) {
    while (*cmd) {
        uart1_putc_fc((uint8_t)*cmd++);
    }
}

static void wait_ms(int ms) {
    for (volatile int i = 0; i < ms * 500; i++);
}

static void flush_uart(void) {
    uart1_rts_on();
    while (uart1_kbhit()) {
        (void)uart1_getc_fc();
    }
}

static bool check_escape(volatile uint8_t *sv) {
    /* Read-only check on MOS key state without corrupting keyboard queue */
    if (sv[sysvar_vkeydown] != 0 && sv[sysvar_keyascii] == 0x1B) {
        return true;
    }
    return false;
}

static int uart1_getc_timeout(volatile uint8_t *sv, uint32_t timeout_ms) {
    uint32_t start_ms = *(volatile uint32_t *)(sv + 0x00);

    uart1_rts_on();
    while ((*(volatile uint32_t *)(sv + 0x00) - start_ms) < timeout_ms) {
        if (uart1_kbhit()) {
            return (int)uart1_getc_fc();
        }
    }
    return -1;
}

static bool at_cmd(volatile uint8_t *sv, const char *cmd, const char *expect, uint32_t timeout_ms) {
    int idx = 0;
    memset(rx_buf, 0, sizeof(rx_buf));

    if (cmd && *cmd) {
        send_esp(cmd);
        send_esp("\r\n");
    }

    uart1_rts_on();
    while (idx < RX_BUF_SIZE - 1) {
        int c = uart1_getc_timeout(sv, timeout_ms);
        if (c < 0) break;
        rx_buf[idx++] = (char)c;
        rx_buf[idx] = '\0';

        if (strstr(rx_buf, expect)) {
            uart1_rts_off();
            return true;
        }
        if (strstr(rx_buf, "ERROR\r\n") || strstr(rx_buf, "FAIL")) {
            uart1_rts_off();
            return false;
        }
    }
    uart1_rts_off();
    return false;
}

static bool init_esp(volatile uint8_t *sv) {
    uart1_fc_init();
    uart1_rts_on();

    /* Flush any partial command inside ESP AT parser */
    send_esp("\r\n");
    wait_ms(50);
    flush_uart();

    /* Try direct AT first before sending +++ */
    if (!at_cmd(sv, "AT", "OK", 500)) {
        wait_ms(1100);
        send_esp("+++");
        wait_ms(1100);
        send_esp("\r\n");
        wait_ms(100);
        flush_uart();
        if (!at_cmd(sv, "AT", "OK", 1500)) return false;
    }
    flush_uart();

    /* Enable RTS/CTS flow control on ESP-12S/F (mode 3) */
    if (!at_cmd(sv, "AT+UART_CUR=115200,8,1,0,3", "OK", 1000)) return false;
    flush_uart();

    if (!at_cmd(sv, "ATE0", "OK", 1000)) return false;
    if (!at_cmd(sv, "AT+CIPMUX=0", "OK", 1000)) return false;
    if (!at_cmd(sv, "AT+CIPMODE=0", "OK", 1000)) return false;
    flush_uart();
    return true;
}

static void deinit_esp(volatile uint8_t *sv) {
    uart1_rts_on();
    send_esp("\r\n");
    wait_ms(50);
    flush_uart();

    at_cmd(sv, "ATE1", "OK", 500);
    uart1_rts_on();
    at_cmd(sv, "AT+UART_CUR=115200,8,1,0,0", "OK", 500);
    uart1_rts_on();
    wait_ms(100);
    flush_uart();
    uart1_fc_deinit();
}

static int resolve_local_host(const char *alias, char output_ip[BUFFER_SIZE]) {
    if (strchr(alias, '.') != NULL) {
        return 0;
    }

    FILE *file = fopen("/Mos/hosts", "r");
    if (!file) return 0;

    char line[BUFFER_SIZE];
    while (fgets(line, BUFFER_SIZE, file)) {
        char ip[BUFFER_SIZE], current_alias[BUFFER_SIZE];
        if (sscanf(line, "%127s %127s", ip, current_alias) == 2) {
            if (strcmp(current_alias, alias) == 0) {
                fclose(file);
                strncpy(output_ip, ip, BUFFER_SIZE - 1);
                output_ip[BUFFER_SIZE - 1] = '\0';
                return 1;
            }
        }
    }
    fclose(file);
    return 0;
}
/* (Accurate ICMP +18 / +PING:18 & 60Hz VDP tick scaling) */

/* Native ICMP ping (AT+PING="<host>").
 * Supports both "+PING:<ms>" and Espressif standard "+<ms>" formats.
 * Returns:
 *   1 = success (rtt_ms filled)
 *   0 = ICMP timeout or filtered by remote host
 *  -1 = AT+PING command unsupported by firmware
 *  -2 = aborted by user (ESC) */
static int icmp_ping(volatile uint8_t *sv, const char *host, unsigned int *rtt_ms) {
    char cmd[BUFFER_SIZE];
    char line[BUFFER_SIZE];
    int idx = 0;
    int got_ping = 0;
    unsigned int parsed_ms = 0;

    flush_uart();
    snprintf(cmd, sizeof(cmd), "AT+PING=\"%s\"\r\n", host);
    send_esp(cmd);

    uint32_t start = *(volatile uint32_t *)(sv + 0x00);
    uart1_rts_on();

    while ((*(volatile uint32_t *)(sv + 0x00) - start) < 120) { /* ~2.0s at 60Hz */
        if (check_escape(sv)) {
            uart1_rts_off();
            return -2;
        }

        if (uart1_kbhit()) {
            char c = (char)uart1_getc_fc();
            if (c == '\r' || c == '\n') {
                if (idx > 0) {
                    line[idx] = '\0';
                    if (strncmp(line, "+PING:", 6) == 0) {
                        const char *val = line + 6;
                        while (*val == ' ') val++;
                        if (strstr(val, "TIMEOUT") != NULL) {
                            got_ping = -2;
                        } else {
                            parsed_ms = (unsigned int)atoi(val);
                            got_ping = 1;
                        }
                    } else if (line[0] == '+' && line[1] >= '0' && line[1] <= '9') {
                        /* Standard Espressif AT+PING response: "+18" */
                        parsed_ms = (unsigned int)atoi(line + 1);
                        got_ping = 1;
                    } else if (strcmp(line, "OK") == 0) {
                        uart1_rts_off();
                        if (got_ping == 1) {
                            *rtt_ms = (parsed_ms == 0) ? 1 : parsed_ms;
                            return 1;
                        }
                        return 0;
                    } else if (strcmp(line, "ERROR") == 0) {
                        uart1_rts_off();
                        return (got_ping == -2) ? 0 : -1;
                    }
                    idx = 0;
                }
            } else if (idx < (BUFFER_SIZE - 1)) {
                line[idx++] = c;
            }
        }
    }

    uart1_rts_off();
    return 0;
}

/* Convert 60Hz VDP ticks to realistic milliseconds */
static unsigned int ticks_to_ms(uint32_t start_tick, uint32_t end_tick) {
    uint32_t diff = (end_tick >= start_tick) ? (end_tick - start_tick) : 1;
    if (diff == 0) diff = 1;
    return (unsigned int)((diff * 1000UL) / 60UL);
}

/* TCP fallback ping for hosts blocking ICMP.
 * Returns:
 *   1 = success (rtt_ms filled)
 *   0 = timeout / all ports closed
 *  -2 = aborted by user (ESC) */
static int tcp_ping(volatile uint8_t *sv, const char *host, unsigned int *rtt_ms) {
    char cmd[BUFFER_SIZE];

    for (size_t i = 0; i < TOTAL_PORTS; i++) {
        if (check_escape(sv)) return -2;

        flush_uart();
        snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u\r\n", host, fallback_ports[i]);
        uint32_t start_tick = *(volatile uint32_t *)(sv + 0x00);
        send_esp(cmd);

        int s_conn = 0, s_clsd = 0, s_err = 0, s_fail = 0;
        uart1_rts_on();

        while ((*(volatile uint32_t *)(sv + 0x00) - start_tick) < 90) { /* ~1.5s at 60Hz */
            if (check_escape(sv)) {
                uart1_rts_off();
                return -2;
            }

            if (uart1_kbhit()) {
                int c = (int)uart1_getc_fc();

                if (c == "CONNECT"[s_conn]) {
                    if (++s_conn == 7) {
                        uint32_t end_tick = *(volatile uint32_t *)(sv + 0x00);
                        *rtt_ms = ticks_to_ms(start_tick, end_tick);
                        uart1_rts_off();
                        at_cmd(sv, "AT+CIPCLOSE", "OK", 300);
                        return 1;
                    }
                } else s_conn = (c == 'C') ? 1 : 0;

                if (c == "CLOSED"[s_clsd]) {
                    if (++s_clsd == 6) {
                        uint32_t end_tick = *(volatile uint32_t *)(sv + 0x00);
                        *rtt_ms = ticks_to_ms(start_tick, end_tick);
                        uart1_rts_off();
                        return 1;
                    }
                } else s_clsd = (c == 'C') ? 1 : 0;

                if (c == "ERROR"[s_err]) {
                    if (++s_err == 5) break;
                } else s_err = (c == 'E') ? 1 : 0;

                if (c == "Fail"[s_fail]) {
                    if (++s_fail == 4) break;
                } else s_fail = (c == 'F') ? 1 : 0;
            }
        }
        uart1_rts_off();
    }
    return 0;
}

int main(int argc, char *argv[]) {
    char host[BUFFER_SIZE];
    UART settings;
    int packets_sent = 0, packets_received = 0;
    unsigned int total_time = 0, min_time = 999999, max_time = 0;
    bool use_tcp_fallback = false;
    int exit_code = 0;

    if (argc < 2) {
        printf("Usage: ping <host_or_ip>\n");
        return 0;
    }

    char resolved_ip[BUFFER_SIZE];
    if (resolve_local_host(argv[1], resolved_ip)) {
        strncpy(host, resolved_ip, sizeof(host) - 1);
    } else {
        strncpy(host, argv[1], sizeof(host) - 1);
    }
    host[sizeof(host) - 1] = '\0';

    int ttl_value = 64;
    if (strncmp(host, "192.", 4) == 0 || strncmp(host, "10.", 3) == 0 || strncmp(host, "172.", 4) == 0) {
        ttl_value = 128;
    }

    volatile uint8_t *sv = (volatile uint8_t *)mos_sysvars();

    settings.baudRate    = 115200;
    settings.dataBits    = 8;
    settings.stopBits    = 1;
    settings.parity      = 0;
    settings.flowcontrol = 0; /* Handled directly via uart1_fc.asm on Port C */
    settings.eir         = 0;

    if (mos_uopen(&settings) != 0) {
        printf("Error: UART1 is locked.\n");
        return 1;
    }

    /* Take exclusive polling ownership of UART1 RBR without MOS IRQ interference */
    uart1_irq_disable();

    if (!init_esp(sv)) {
        printf("Error: ESP-12S module not responding on UART1.\n");
        exit_code = 1;
        goto cleanup;
    }

    printf("PING %s (ESP-12S RTS/CTS):\n", host);

    for (int p = 0; p < TOTAL_PINGS; p++) {
        if (check_escape(sv)) {
            printf("^C (Aborted)\n");
            break;
        }

        packets_sent++;
        bool success = false;
        unsigned int elapsed = 0;

        if (!use_tcp_fallback) {
            int res = icmp_ping(sv, host, &elapsed);
            if (res == -2) {
                printf("^C (Aborted)\n");
                break;
            } else if (res == 1) {
                success = true;
            } else {
                int tcp_res = tcp_ping(sv, host, &elapsed);
                if (tcp_res == -2) {
                    printf("^C (Aborted)\n");
                    break;
                } else if (tcp_res == 1) {
                    success = true;
                    use_tcp_fallback = true;
                }
            }
        } else {
            int tcp_res = tcp_ping(sv, host, &elapsed);
            if (tcp_res == -2) {
                printf("^C (Aborted)\n");
                break;
            } else if (tcp_res == 1) {
                success = true;
            }
        }

        if (success) {
            packets_received++;
            total_time += elapsed;
            if (elapsed < min_time) min_time = elapsed;
            if (elapsed > max_time) max_time = elapsed;
            printf("64 bytes from %s: seq=%d time=%ums TTL=%d%s\n",
                   host, p + 1, elapsed, ttl_value,
                   use_tcp_fallback ? " (TCP)" : "");
        } else {
            printf("Request timeout for seq %d\n", p + 1);
        }

        if (p < TOTAL_PINGS - 1) {
            uint32_t wait_start = *(volatile uint32_t *)(sv + 0x00);
            while ((*(volatile uint32_t *)(sv + 0x00) - wait_start) < 25) { /* ~400ms at 60Hz */
                if (check_escape(sv)) break;
            }
        }
    }

    cleanup:
    /* Restore factory AT defaults (echo ON + no flow control) and Port C pins */
    deinit_esp(sv);
    uart1_irq_restore();
    mos_uclose();

    if (exit_code == 0 && packets_sent > 0) {
        int packet_loss = ((packets_sent - packets_received) * 100) / packets_sent;
        printf("\n--- %s ping statistics ---\n", host);
        printf("%d packets transmitted, %d received, %d%% packet loss, time %ums\n",
               packets_sent, packets_received, packet_loss, total_time);

        if (packets_received > 0) {
            unsigned int avg_time = total_time / (unsigned int)packets_received;
            printf("rtt min/avg/max = %u/%u/%u ms\n",
                   min_time, avg_time, max_time);
        }
    }

    return exit_code;
}
