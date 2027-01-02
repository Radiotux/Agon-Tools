/* netstat.c - (ESP-12S/F RTS/CTS + UART1_IER isolation, preserves active sockets) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <agon/mos.h>

#define BUFFER_SIZE 64
#define LINE_BUF_SIZE 160
#define RX_BUF_SIZE 1024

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

/* Exclusive polling ownership of UART1 RBR without MOS IRQ interference */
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

static int uart1_getc_timeout(volatile uint8_t *sv, uint32_t timeout_ticks) {
    uint32_t start = *(volatile uint32_t *)(sv + 0x00);

    uart1_rts_on();
    while ((*(volatile uint32_t *)(sv + 0x00) - start) < timeout_ticks) {
        if (uart1_kbhit()) {
            return (int)uart1_getc_fc();
        }
    }
    return -1;
}

static bool at_cmd(volatile uint8_t *sv, const char *cmd, const char *expect, uint32_t timeout_ticks) {
    int idx = 0;
    memset(rx_buf, 0, sizeof(rx_buf));

    if (cmd && *cmd) {
        send_esp(cmd);
        send_esp("\r\n");
    }

    uart1_rts_on();
    while (idx < RX_BUF_SIZE - 1) {
        int c = uart1_getc_timeout(sv, timeout_ticks);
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

/* Note: Do NOT alter CIPMUX/CIPMODE here so existing sockets remain visible */
static bool init_esp(volatile uint8_t *sv) {
    uart1_fc_init();
    uart1_rts_on();

    send_esp("\r\n");
    wait_ms(50);
    flush_uart();

    if (!at_cmd(sv, "AT", "OK", 30)) {
        wait_ms(1100);
        send_esp("+++");
        wait_ms(1100);
        send_esp("\r\n");
        wait_ms(100);
        flush_uart();
        if (!at_cmd(sv, "AT", "OK", 90)) return false;
    }
    flush_uart();

    /* Enable RTS/CTS flow control on ESP-12S/F (mode 3) */
    if (!at_cmd(sv, "AT+UART_CUR=115200,8,1,0,3", "OK", 60)) return false;
    flush_uart();

    if (!at_cmd(sv, "ATE0", "OK", 60)) return false;
    flush_uart();
    return true;
}

static void deinit_esp(volatile uint8_t *sv) {
    uart1_rts_on();
    send_esp("\r\n");
    wait_ms(50);
    flush_uart();

    at_cmd(sv, "ATE1", "OK", 30);
    uart1_rts_on();
    at_cmd(sv, "AT+UART_CUR=115200,8,1,0,0", "OK", 30);
    uart1_rts_on();
    wait_ms(100);
    flush_uart();
    uart1_fc_deinit();
}
/* netstat.c - (/Mos/hosts lookup, Wi-Fi/stack state & socket table parser) */

static bool lookup_ip_in_hosts(const char *target_ip, char *out_name, size_t max_len) {
    FILE *file = fopen("/Mos/hosts", "r");
    if (!file) return false;

    char line[LINE_BUF_SIZE];
    while (fgets(line, sizeof(line), file)) {
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';

        char *ip = strtok(line, " \t\r\n");
        if (!ip) continue;

        if (strcmp(ip, target_ip) == 0) {
            char *alias = strtok(NULL, " \t\r\n");
            if (alias) {
                strncpy(out_name, alias, max_len - 1);
                out_name[max_len - 1] = '\0';
                fclose(file);
                return true;
            }
        }
    }
    fclose(file);
    return false;
}

static const char *decode_cip_status(int code) {
    switch (code) {
        case 2: return "CONNECTED (AP Associated, IP Acquired)";
        case 3: return "ACTIVE SOCKETS (TCP/UDP Session Open)";
        case 4: return "DISCONNECTED (Sockets Closed, AP Linked)";
        case 5: return "NO WIFI (Not Associated to Access Point)";
        default: return "UNKNOWN";
    }
}

static void parse_and_display_sockets(char *status_dump, bool numeric_only) {
    char *line = strtok(status_dump, "\n");
    int connections_found = 0;

    printf("%-4s %-7s %-22s %-8s %-8s %-12s\n",
           "ID", "Proto", "Remote Address", "R-Port", "L-Port", "Role/State");
    printf("------------------------------------------------------------------------\n");

    while (line != NULL) {
        char *status_ptr = strstr(line, "+CIPSTATUS:");
        if (status_ptr != NULL) {
            int id = 0;
            char proto[12];
            char remote_ip[40];
            int remote_port = 0;
            int local_port = 0;
            int tetype = 0;

            memset(proto, 0, sizeof(proto));
            memset(remote_ip, 0, sizeof(remote_ip));

            if (sscanf(status_ptr, "+CIPSTATUS:%d,\"%11[^\"]\",\"%39[^\"]\",%d,%d,%d",
                &id, proto, remote_ip, &remote_port, &local_port, &tetype) >= 4) {
                char remote_display[64];
            char alias[BUFFER_SIZE];

            if (!numeric_only && lookup_ip_in_hosts(remote_ip, alias, sizeof(alias))) {
                snprintf(remote_display, sizeof(remote_display), "%s", alias);
            } else {
                strncpy(remote_display, remote_ip, sizeof(remote_display) - 1);
                remote_display[sizeof(remote_display) - 1] = '\0';
            }

            const char *role_str = (tetype == 1) ? "SERVER/EST" : "CLIENT/EST";
            printf("%-4d %-7s %-22s %-8d %-8d %-12s\n",
                   id, proto, remote_display, remote_port, local_port, role_str);
            connections_found++;
                }
        }
        line = strtok(NULL, "\n");
    }

    if (connections_found == 0) {
        printf("(No active TCP/UDP sockets currently open)\n");
    }
    printf("========================================================================\n");
}
/* netstat.c - (main entry point: Wi-Fi/TCP stack overview + socket table) */

int main(int argc, char *argv[]) {
    UART settings;
    char status_dump[RX_BUF_SIZE];
    char ssid[BUFFER_SIZE] = "Not connected";
    char local_ip[BUFFER_SIZE] = "0.0.0.0";
    char mux_mode[24] = "Unknown";
    char recv_mode[24] = "Active (0)";
    int link_status_code = -1;
    int rssi = 0;
    bool numeric_only = false;
    int exit_code = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: netstat       (show Wi-Fi/TCP state & active sockets with /Mos/hosts)\n");
            printf("       netstat -n    (show numerical IP addresses only)\n");
            return 0;
        } else if (strcmp(argv[i], "-n") == 0) {
            numeric_only = true;
        }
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

    uart1_irq_disable();

    if (!init_esp(sv)) {
        printf("Error: ESP-12S module not responding on UART1.\n");
        exit_code = 1;
        goto cleanup;
    }

    /* 1. Query Wi-Fi AP association & RSSI */
    if (at_cmd(sv, "AT+CWJAP?", "OK", 50)) {
        char *p = strstr(rx_buf, "+CWJAP:\"");
        if (p) {
            p += 8;
            size_t k = 0;
            while (*p && *p != '"' && k < (sizeof(ssid) - 1)) {
                ssid[k++] = *p++;
            }
            ssid[k] = '\0';
            /* Format: +CWJAP:"ssid","bssid",channel,rssi */
            char bssid[32];
            int ch = 0, parsed_rssi = 0;
            if (sscanf(p, "\",\"%31[^\"]\",%d,%d", bssid, &ch, &parsed_rssi) == 3) {
                rssi = parsed_rssi;
            }
        }
    }
    flush_uart();

    /* 2. Query local IP address via AT+CIFSR (compact single-line STAIP) */
    if (at_cmd(sv, "AT+CIFSR", "OK", 50)) {
        char *p = strstr(rx_buf, "+CIFSR:STAIP,\"");
        if (p) {
            p += 14;
            size_t k = 0;
            while (*p && *p != '"' && k < (sizeof(local_ip) - 1)) {
                local_ip[k++] = *p++;
            }
            local_ip[k] = '\0';
        }
    }
    flush_uart();

    /* 3. Query connection multiplexing & receive mode */
    if (at_cmd(sv, "AT+CIPMUX?", "OK", 40)) {
        char *p = strstr(rx_buf, "+CIPMUX:");
        if (p) {
            int m = atoi(p + 8);
            strcpy(mux_mode, (m == 1) ? "Multiple (1)" : "Single (0)");
        }
    }
    flush_uart();

    if (at_cmd(sv, "AT+CIPRECVMODE?", "OK", 40)) {
        char *p = strstr(rx_buf, "+CIPRECVMODE:");
        if (p) {
            int rm = atoi(p + 13);
            strcpy(recv_mode, (rm == 1) ? "Passive (1)" : "Active (0)");
        }
    }
    flush_uart();

    /* 4. Query TCP/UDP stack status & open sockets */
    if (!at_cmd(sv, "AT+CIPSTATUS", "OK", 60)) {
        printf("Error: Timeout waiting for ESP-12S status response.\n");
        exit_code = 1;
        goto cleanup;
    }

    strncpy(status_dump, rx_buf, sizeof(status_dump) - 1);
    status_dump[sizeof(status_dump) - 1] = '\0';

    char *st_ptr = strstr(status_dump, "STATUS:");
    if (st_ptr) {
        link_status_code = atoi(st_ptr + 7);
    }

    printf("\nAgon Network & Socket Statistics (ESP-12S RTS/CTS)\n");
    printf("========================================================================\n");
    if (strcmp(ssid, "Not connected") != 0 && rssi != 0) {
        printf("Wi-Fi SSID:     %-24s (RSSI: %d dBm)\n", ssid, rssi);
    } else {
        printf("Wi-Fi SSID:     %s\n", ssid);
    }
    printf("Local IP:       %-24s MUX: %s | RX: %s\n", local_ip, mux_mode, recv_mode);
    printf("Stack State:    [%d] %s\n", link_status_code, decode_cip_status(link_status_code));
    printf("========================================================================\n");

    parse_and_display_sockets(status_dump, numeric_only);

    cleanup:
    deinit_esp(sv);
    uart1_irq_restore();
    mos_uclose();
    return exit_code;
}
