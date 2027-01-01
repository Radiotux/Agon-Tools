/* route.c - Part 1 of 3 (ESP-12S/F RTS/CTS + UART1_IER isolation) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <agon/mos.h>

#define BUFFER_SIZE 64
#define LINE_BUF_SIZE 160
#define RX_BUF_SIZE 512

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
    if (!at_cmd(sv, "AT+CIPMUX=0", "OK", 60)) return false;
    if (!at_cmd(sv, "AT+CIPMODE=0", "OK", 60)) return false;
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
/* route.c - Part 2 of 3 (Subnet bitwise math, /Mos/hosts lookup & gateway check) */

static bool extract_token_from_rx(const char *token, char *output, size_t max_len) {
    char *p = strstr(rx_buf, token);
    if (!p) return false;
    p += strlen(token);
    size_t i = 0;
    while (*p && *p != '"' && *p != '\r' && *p != '\n' && i < (max_len - 1)) {
        output[i++] = *p++;
    }
    output[i] = '\0';
    return (i > 0);
}

/* True bitwise network address calculation: Network = IP & Netmask */
static void compute_network_addr(const char *ip, const char *mask, char *out_net, size_t max_len) {
    unsigned int i1 = 0, i2 = 0, i3 = 0, i4 = 0;
    unsigned int m1 = 0, m2 = 0, m3 = 0, m4 = 0;

    if (sscanf(ip, "%u.%u.%u.%u", &i1, &i2, &i3, &i4) == 4 &&
        sscanf(mask, "%u.%u.%u.%u", &m1, &m2, &m3, &m4) == 4) {
        snprintf(out_net, max_len, "%u.%u.%u.%u",
                 (i1 & m1), (i2 & m2), (i3 & m3), (i4 & m4));
        } else {
            strncpy(out_net, "0.0.0.0", max_len - 1);
            out_net[max_len - 1] = '\0';
        }
}

/* Reverse lookup in /Mos/hosts */
static bool lookup_ip_in_hosts(const char *target_ip, char *out_name, size_t max_len) {
    FILE *file = fopen("/Mos/hosts", "r");
    if (!file) return false;

    char line[LINE_BUF_SIZE];
    while (fgets(line, sizeof(line), file)) {
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';

        char *tok = strtok(line, " \t\r\n");
        if (!tok) continue;

        if (strcmp(tok, target_ip) == 0) {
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

/* Fast ICMP reachability check for the Default Gateway (-c option) */
static bool check_gateway_alive(volatile uint8_t *sv, const char *gw_ip, unsigned int *rtt_ms) {
    char cmd[BUFFER_SIZE];
    char line[BUFFER_SIZE];
    int idx = 0;
    int got_ping = 0;
    unsigned int parsed_ms = 0;

    flush_uart();
    snprintf(cmd, sizeof(cmd), "AT+PING=\"%s\"\r\n", gw_ip);
    send_esp(cmd);

    uint32_t start = *(volatile uint32_t *)(sv + 0x00);
    uart1_rts_on();

    while ((*(volatile uint32_t *)(sv + 0x00) - start) < 30) { /* ~500ms at 60Hz */
        if (uart1_kbhit()) {
            char c = (char)uart1_getc_fc();
            if (c == '\r' || c == '\n') {
                if (idx > 0) {
                    line[idx] = '\0';
                    if (strncmp(line, "+PING:", 6) == 0) {
                        const char *val = line + 6;
                        while (*val == ' ') val++;
                        if (strstr(val, "TIMEOUT") == NULL) {
                            parsed_ms = (unsigned int)atoi(val);
                            got_ping = 1;
                        }
                    } else if (line[0] == '+' && line[1] >= '0' && line[1] <= '9') {
                        parsed_ms = (unsigned int)atoi(line + 1);
                        got_ping = 1;
                    } else if (strcmp(line, "OK") == 0) {
                        uart1_rts_off();
                        if (got_ping == 1) {
                            *rtt_ms = (parsed_ms == 0) ? 1 : parsed_ms;
                            return true;
                        }
                        return false;
                    } else if (strcmp(line, "ERROR") == 0) {
                        uart1_rts_off();
                        return false;
                    }
                    idx = 0;
                }
            } else if (idx < (BUFFER_SIZE - 1)) {
                line[idx++] = c;
            }
        }
    }

    uart1_rts_off();
    return false;
}
/* route.c - Part 3 of 3 (main entry point & Unix-style routing table output) */

int main(int argc, char *argv[]) {
    UART settings;
    char local_ip[BUFFER_SIZE] = "0.0.0.0";
    char netmask[BUFFER_SIZE]  = "0.0.0.0";
    char gateway[BUFFER_SIZE]  = "0.0.0.0";
    char subnet[BUFFER_SIZE]   = "0.0.0.0";
    char gw_display[BUFFER_SIZE];
    char host_alias[BUFFER_SIZE];
    bool numeric_only  = false;
    bool check_gateway = false;
    bool gw_alive      = false;
    unsigned int gw_rtt = 0;
    int exit_code = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("Usage: route        (show IP routing table with /Mos/hosts names)\n");
            printf("       route -n     (show numerical IP addresses only)\n");
            printf("       route -c     (check Default Gateway reachability via ICMP)\n");
            return 0;
        } else if (strcmp(argv[i], "-n") == 0) {
            numeric_only = true;
        } else if (strcmp(argv[i], "-c") == 0) {
            check_gateway = true;
        } else if (strcmp(argv[i], "-cn") == 0 || strcmp(argv[i], "-nc") == 0) {
            numeric_only = true;
            check_gateway = true;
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

    if (at_cmd(sv, "AT+CIPSTA?", "OK", 50)) {
        extract_token_from_rx("+CIPSTA:ip:\"", local_ip, sizeof(local_ip));
        extract_token_from_rx("+CIPSTA:gateway:\"", gateway, sizeof(gateway));
        extract_token_from_rx("+CIPSTA:netmask:\"", netmask, sizeof(netmask));
    }
    flush_uart();

    if (check_gateway && strcmp(gateway, "0.0.0.0") != 0) {
        gw_alive = check_gateway_alive(sv, gateway, &gw_rtt);
    }

    compute_network_addr(local_ip, netmask, subnet, sizeof(subnet));

    /* Resolve Gateway display string */
    if (!numeric_only && strcmp(gateway, "0.0.0.0") != 0 &&
        lookup_ip_in_hosts(gateway, host_alias, sizeof(host_alias))) {
        snprintf(gw_display, sizeof(gw_display), "%s", host_alias);
        } else {
            strncpy(gw_display, gateway, sizeof(gw_display) - 1);
            gw_display[sizeof(gw_display) - 1] = '\0';
        }

        printf("\nAgon IP Routing Table (ESP-12S RTS/CTS)\n");
    printf("==========================================================================\n");
    printf("%-16s %-18s %-16s %-7s %-7s %s\n",
           "Destination", "Gateway", "Genmask", "Flags", "Metric", "Iface");
    printf("--------------------------------------------------------------------------\n");

    /* 1. Default Gateway Route */
    if (strcmp(gateway, "0.0.0.0") != 0) {
        printf("%-16s %-18s %-16s %-7s %-7d %s\n",
               numeric_only ? "0.0.0.0" : "default",
               gw_display, netmask, "UG", 0, "wlan0");
    }

    /* 2. Directly connected local subnet route (IP & Netmask) */
    if (strcmp(subnet, "0.0.0.0") != 0) {
        printf("%-16s %-18s %-16s %-7s %-7d %s\n",
               subnet, numeric_only ? "0.0.0.0" : "*", netmask, "U", 0, "wlan0");
    }

    /* 3. Local Loopback interface */
    printf("%-16s %-18s %-16s %-7s %-7d %s\n",
           "127.0.0.0", numeric_only ? "0.0.0.0" : "*", "255.0.0.0", "U", 0, "lo");

    printf("==========================================================================\n");

    if (check_gateway && strcmp(gateway, "0.0.0.0") != 0) {
        if (gw_alive) {
            printf("Gateway status: %s (%s) is UP (ICMP RTT: %u ms)\n",
                   gw_display, gateway, gw_rtt);
        } else {
            printf("Gateway status: %s (%s) is UNREACHABLE (ICMP timeout)\n",
                   gw_display, gateway);
        }
    }

    cleanup:
    deinit_esp(sv);
    uart1_irq_restore();
    mos_uclose();
    return exit_code;
}
