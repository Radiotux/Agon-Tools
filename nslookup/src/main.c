/* nslookup.c - (ESP-12S/F RTS/CTS + UART1_IER isolation) */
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
/* nslookup.c - (/Mos/hosts forward/reverse lookup & DNS response parsing) */

static bool is_valid_ipv4(const char *str) {
    unsigned int a, b, c, d;
    char extra;
    if (sscanf(str, "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra) != 4) {
        return false;
    }
    return (a <= 255 && b <= 255 && c <= 255 && d <= 255);
}

/* Forward lookup in /Mos/hosts: resolves alias -> IP */
static bool lookup_name_in_hosts(const char *query_name, char *out_ip, size_t max_len) {
    FILE *file = fopen("/Mos/hosts", "r");
    if (!file) return false;

    char line[LINE_BUF_SIZE];
    while (fgets(line, sizeof(line), file)) {
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';

        char *ip = strtok(line, " \t\r\n");
        if (!ip) continue;

        char *alias = strtok(NULL, " \t\r\n");
        while (alias) {
            if (strcmp(alias, query_name) == 0) {
                strncpy(out_ip, ip, max_len - 1);
                out_ip[max_len - 1] = '\0';
                fclose(file);
                return true;
            }
            alias = strtok(NULL, " \t\r\n");
        }
    }
    fclose(file);
    return false;
}

/* Reverse lookup in /Mos/hosts: resolves IP -> alias(es) */
static bool lookup_ip_in_hosts(const char *target_ip, char *out_names, size_t max_len) {
    FILE *file = fopen("/Mos/hosts", "r");
    if (!file) return false;

    char line[LINE_BUF_SIZE];
    while (fgets(line, sizeof(line), file)) {
        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';

        char *ip = strtok(line, " \t\r\n");
        if (!ip) continue;

        if (strcmp(ip, target_ip) == 0) {
            out_names[0] = '\0';
            char *alias = strtok(NULL, " \t\r\n");
            bool first = true;
            while (alias) {
                if (!first) {
                    strncat(out_names, ", ", max_len - strlen(out_names) - 1);
                }
                strncat(out_names, alias, max_len - strlen(out_names) - 1);
                first = false;
                alias = strtok(NULL, " \t\r\n");
            }
            if (!first) {
                fclose(file);
                return true;
            }
        }
    }
    fclose(file);
    return false;
}

static bool extract_token_from_rx(const char *token, char *output, size_t max_len) {
    char *p = strstr(rx_buf, token);
    if (!p) return false;
    p += strlen(token);
    while (*p == ' ' || *p == '"') p++;

    size_t i = 0;
    while (*p && *p != '"' && *p != ',' && *p != '\r' && *p != '\n' && i < (max_len - 1)) {
        output[i++] = *p++;
    }
    output[i] = '\0';
    return (i > 0);
}
/* nslookup.c - (main entry point: local /Mos/hosts + remote DNS query) */

int main(int argc, char *argv[]) {
    UART settings;
    char ip_resolved[BUFFER_SIZE] = "0.0.0.0";
    char reverse_names[LINE_BUF_SIZE] = "";
    char dns_server[BUFFER_SIZE] = "Gateway DNS";
    char gateway_ip[BUFFER_SIZE] = "";
    char cmd_buffer[BUFFER_SIZE + 32];
    volatile uint8_t *sv = (volatile uint8_t *)mos_sysvars();
    int exit_code = 0;

    if (argc < 2 || strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
        printf("Usage: nslookup <domain_name | host_alias | ip_address>\n");
        printf("Examples:\n");
        printf("  *nslookup github.com\n");
        printf("  *nslookup router1\n");
        printf("  *nslookup 192.168.0.1\n");
        return 0;
    }

    const char *query = argv[1];

    /* 1. Fast local resolution from /Mos/hosts (no UART traffic required) */
    if (is_valid_ipv4(query)) {
        if (lookup_ip_in_hosts(query, reverse_names, sizeof(reverse_names))) {
            printf("\nAgon DNS Resolution Utility\n");
            printf("====================================================================\n");
            printf("Server:         /Mos/hosts (Local Static Table)\n");
            printf("IP Query:       %-30s\n", query);
            printf("Hostname(s):    %-30s\n", reverse_names);
            printf("Query Time:     0 ms (local)\n");
            printf("====================================================================\n");
            return 0;
        }
    } else {
        if (lookup_name_in_hosts(query, ip_resolved, sizeof(ip_resolved))) {
            printf("\nAgon DNS Resolution Utility\n");
            printf("====================================================================\n");
            printf("Server:         /Mos/hosts (Local Static Table)\n");
            printf("Host Query:     %-30s\n", query);
            printf("Address:        %-30s\n", ip_resolved);
            printf("Query Time:     0 ms (local)\n");
            printf("====================================================================\n");
            return 0;
        }
    }

    /* 2. Remote DNS query via ESP-12S (with RTS/CTS hardware flow control) */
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

    /* Detect active DNS server or fallback to Default Gateway IP */
    if (at_cmd(sv, "AT+CIPDNS?", "OK", 40)) {
        if (!extract_token_from_rx("+CIPDNS:", dns_server, sizeof(dns_server))) {
            strcpy(dns_server, "Gateway DNS");
        }
    }
    flush_uart();

    if (strcmp(dns_server, "Gateway DNS") == 0 || strcmp(dns_server, "0.0.0.0") == 0) {
        if (at_cmd(sv, "AT+CIPSTA?", "OK", 40)) {
            if (extract_token_from_rx("+CIPSTA:gateway:\"", gateway_ip, sizeof(gateway_ip))) {
                snprintf(dns_server, sizeof(dns_server), "%s (Gateway DNS)", gateway_ip);
            }
        }
        flush_uart();
    }

    /* Handle reverse lookup miss for an IPv4 address */
    if (is_valid_ipv4(query)) {
        printf("\nAgon DNS Resolution Utility (ESP-12S RTS/CTS)\n");
        printf("====================================================================\n");
        printf("Server:         %-30s\n", dns_server);
        printf("IP Query:       %-30s\n", query);
        printf("Status:         No PTR / local alias found for %s\n", query);
        printf("====================================================================\n");
        goto cleanup;
    }

    snprintf(cmd_buffer, sizeof(cmd_buffer), "AT+CIPDOMAIN=\"%s\"", query);

    uint32_t start_tick = *(volatile uint32_t *)(sv + 0x00);
    bool resolved = at_cmd(sv, cmd_buffer, "OK", 240); /* ~4.0s DNS timeout */
    uint32_t end_tick = *(volatile uint32_t *)(sv + 0x00);

    if (resolved) {
        extract_token_from_rx("+CIPDOMAIN:", ip_resolved, sizeof(ip_resolved));
    }

    if (!resolved || strcmp(ip_resolved, "0.0.0.0") == 0) {
        printf("\nError: Could not resolve host name '%s'. Check connectivity or DNS settings.\n", query);
        goto cleanup;
    }

    uint32_t diff = (end_tick >= start_tick) ? (end_tick - start_tick) : 1;
    if (diff == 0) diff = 1;
    unsigned int query_ms = (unsigned int)((diff * 1000UL) / 60UL);

    printf("\nAgon DNS Resolution Utility (ESP-12S RTS/CTS)\n");
    printf("====================================================================\n");
    printf("Server:         %-30s\n", dns_server);
    printf("Host Query:     %-30s\n", query);
    printf("Address:        %-30s\n", ip_resolved);
    printf("Query Time:     %u ms\n", query_ms);
    printf("====================================================================\n");

    cleanup:
    deinit_esp(sv);
    uart1_irq_restore();
    mos_uclose();
    return exit_code;
}
