/* arp.c - Part 1 of 2 (ESP-12S/F RTS/CTS + UART1_IER isolation + /Mos/hosts) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <agon/mos.h>

#define BUFFER_SIZE 64
#define LINE_BUF_SIZE 160
#define RX_BUF_SIZE 512

/* Fast LAN TCP probe ports when ICMP is blocked by local firewall */
const uint16_t lan_probe_ports[] = { 80, 445, 22, 139, 443, 21, 23, 70 };
#define TOTAL_PROBE_PORTS (sizeof(lan_probe_ports) / sizeof(lan_probe_ports[0]))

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

static bool check_escape(volatile uint8_t *sv) {
    return (sv[sysvar_vkeydown] != 0 && sv[sysvar_keyascii] == 0x1B);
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

/* Reverse lookup in /Mos/hosts: finds hostname(s) for a given IP */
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
/* arp.c - Part 2A (Clean LAN ICMP & TCP CONNECT-only probes + /Mos/hosts scan) */

/* Fast LAN ICMP probe (short timeout tuned for local subnet).
 * Returns:
 *   1 = host alive (rtt_ms filled)
 *   0 = no ICMP reply
 *  -2 = aborted by user (ESC) */
static int lan_icmp_probe(volatile uint8_t *sv, const char *ip, unsigned int *rtt_ms) {
    char cmd[BUFFER_SIZE];
    char line[BUFFER_SIZE];
    int idx = 0;
    int got_ping = 0;
    unsigned int parsed_ms = 0;

    flush_uart();
    snprintf(cmd, sizeof(cmd), "AT+PING=\"%s\"\r\n", ip);
    send_esp(cmd);

    uint32_t start = *(volatile uint32_t *)(sv + 0x00);
    uart1_rts_on();

    /* 12 ticks (~200ms at 60Hz) is plenty for local LAN ICMP */
    while ((*(volatile uint32_t *)(sv + 0x00) - start) < 12) {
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
                            got_ping = -1;
                        } else {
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
                            return 1;
                        }
                        return 0;
                    } else if (strcmp(line, "ERROR") == 0) {
                        uart1_rts_off();
                        return 0;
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

/* Fast LAN TCP probe for devices blocking ICMP (only counts genuine CONNECT) */
static int lan_tcp_probe(volatile uint8_t *sv, const char *ip, unsigned int *rtt_ms) {
    char cmd[BUFFER_SIZE];

    /* Probe common LAN service ports (HTTP, SMB, SSH, NetBIOS, HTTPS) */
    for (size_t i = 0; i < 5; i++) {
        if (check_escape(sv)) return -2;

        flush_uart();
        snprintf(cmd, sizeof(cmd), "AT+CIPSTART=\"TCP\",\"%s\",%u\r\n", ip, lan_probe_ports[i]);
        uint32_t start_tick = *(volatile uint32_t *)(sv + 0x00);
        send_esp(cmd);

        int s_conn = 0, s_err = 0, s_fail = 0;
        uart1_rts_on();

        /* 10 ticks (~166ms at 60Hz): genuine LAN SYN-ACK arrives in <20ms */
        while ((*(volatile uint32_t *)(sv + 0x00) - start_tick) < 10) {
            if (check_escape(sv)) {
                uart1_rts_off();
                return -2;
            }

            if (uart1_kbhit()) {
                int c = (int)uart1_getc_fc();

                if (c == "CONNECT"[s_conn]) {
                    if (++s_conn == 7) {
                        uint32_t diff = *(volatile uint32_t *)(sv + 0x00) - start_tick;
                        *rtt_ms = (diff == 0) ? 1 : (unsigned int)((diff * 1000UL) / 60UL);
                        uart1_rts_off();
                        at_cmd(sv, "AT+CIPCLOSE", "OK", 25);
                        return 1;
                    }
                } else s_conn = (c == 'C') ? 1 : 0;

                if (c == "ERROR"[s_err]) {
                    if (++s_err == 5) break;
                } else s_err = (c == 'E') ? 1 : 0;

                if (c == "Fail"[s_fail]) {
                    if (++s_fail == 4) break;
                } else s_fail = (c == 'F') ? 1 : 0;
            }
        }
        uart1_rts_off();
        /* Close any pending half-open SYN socket before trying next port/host */
        at_cmd(sv, "AT+CIPCLOSE", "OK", 15);
    }
    return 0;
}

/* Probe a single LAN host using ICMP first, then TCP fallback */
static int probe_lan_host(volatile uint8_t *sv, const char *ip, unsigned int *rtt_ms, const char **proto) {
    int res = lan_icmp_probe(sv, ip, rtt_ms);
    if (res == -2) return -2;
    if (res == 1) {
        *proto = "ICMP";
        return 1;
    }

    res = lan_tcp_probe(sv, ip, rtt_ms);
    if (res == -2) return -2;
    if (res == 1) {
        *proto = "TCP";
        return 1;
    }
    return 0;
}

static void print_arp_row(const char *ip, const char *mac, const char *status, const char *hostname) {
    printf("%-16s %-18s %-14s %s\n", ip, mac, status, hostname);
}

/* Scan all entries defined in /Mos/hosts */
static void scan_hosts_file(volatile uint8_t *sv, const char *local_ip, const char *gateway_ip) {
    FILE *file = fopen("/Mos/hosts", "r");
    if (!file) return;

    char line[LINE_BUF_SIZE];
    while (fgets(line, sizeof(line), file)) {
        if (check_escape(sv)) {
            printf("^C (Aborted)\n");
            break;
        }

        char *comment = strchr(line, '#');
        if (comment) *comment = '\0';

        char *ip = strtok(line, " \t\r\n");
        if (!ip) continue;

        if (strncmp(ip, "127.", 4) == 0 ||
            strcmp(ip, local_ip) == 0 ||
            strcmp(ip, gateway_ip) == 0) {
            continue;
            }

            char *alias = strtok(NULL, " \t\r\n");
        if (!alias) alias = "-";

        unsigned int rtt = 0;
        const char *proto = "";
        int alive = probe_lan_host(sv, ip, &rtt, &proto);
        if (alive == -2) {
            printf("^C (Aborted)\n");
            break;
        } else if (alive == 1) {
            char st[24];
            snprintf(st, sizeof(st), "%s (%ums)", proto, rtt);
            print_arp_row(ip, "<dynamic>", st, alias);
        }
    }
    fclose(file);
}
/* arp.c - Part 2B (main entry point & subnet sweep) */

int main(int argc, char *argv[]) {
    UART settings;
    char local_ip[BUFFER_SIZE] = "0.0.0.0";
    char gateway_ip[BUFFER_SIZE] = "0.0.0.0";
    char station_mac[BUFFER_SIZE] = "00:00:00:00:00:00";
    char host_name[BUFFER_SIZE];
    bool full_scan = false;
    int scan_start = 1, scan_end = 254;
    int exit_code = 0;

    if (argc >= 2) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            printf("Usage: arp              (show ARP table + /Mos/hosts active entries)\n");
            printf("       arp -s           (scan full /24 local subnet .1 to .254)\n");
            printf("       arp <start> <end> (scan subnet host range, e.g. arp 1 50)\n");
            return 0;
        } else if (strcmp(argv[1], "-s") == 0 || strcmp(argv[1], "-a") == 0) {
            full_scan = true;
        } else if (argc >= 3) {
            scan_start = atoi(argv[1]);
            scan_end   = atoi(argv[2]);
            if (scan_start < 1) scan_start = 1;
            if (scan_end > 254) scan_end = 254;
            if (scan_start <= scan_end) full_scan = true;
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

    if (at_cmd(sv, "AT+CIPSTAMAC?", "OK", 40)) {
        extract_token_from_rx("+CIPSTAMAC:\"", station_mac, sizeof(station_mac));
    }
    flush_uart();

    if (at_cmd(sv, "AT+CIPSTA?", "OK", 40)) {
        extract_token_from_rx("+CIPSTA:ip:\"", local_ip, sizeof(local_ip));
        extract_token_from_rx("+CIPSTA:gateway:\"", gateway_ip, sizeof(gateway_ip));
    }
    flush_uart();

    printf("\nAgon ARP & LAN Neighbor Table (ESP-12S RTS/CTS)\n");
    printf("======================================================================\n");
    printf("%-16s %-18s %-14s %s\n", "Address", "HWaddress", "State", "Hostname (/Mos/hosts)");
    printf("----------------------------------------------------------------------\n");

    /* 1. Local Agon interface */
    if (!lookup_ip_in_hosts(local_ip, host_name, sizeof(host_name))) {
        strcpy(host_name, "agon-local");
    }
    print_arp_row(local_ip, station_mac, "local-if", host_name);

    /* 2. Default Gateway */
    if (strcmp(gateway_ip, "0.0.0.0") != 0) {
        if (!lookup_ip_in_hosts(gateway_ip, host_name, sizeof(host_name))) {
            strcpy(host_name, "gateway");
        }
        print_arp_row(gateway_ip, "<dynamic>", "gateway", host_name);
    }

    /* 3. Active neighbors: either full subnet sweep or /Mos/hosts check */
    if (full_scan) {
        char prefix[32];
        strncpy(prefix, local_ip, sizeof(prefix) - 1);
        prefix[sizeof(prefix) - 1] = '\0';
        char *last_dot = strrchr(prefix, '.');

        if (last_dot) {
            *last_dot = '\0';
            int found_count = 0;

            for (int h = scan_start; h <= scan_end; h++) {
                if (check_escape(sv)) {
                    printf("^C (Scan aborted at .%d)\n", h);
                    break;
                }

                char target_ip[32];
                snprintf(target_ip, sizeof(target_ip), "%s.%d", prefix, h);

                if (strcmp(target_ip, local_ip) == 0 || strcmp(target_ip, gateway_ip) == 0) {
                    continue;
                }

                unsigned int rtt = 0;
                const char *proto = "";
                int alive = probe_lan_host(sv, target_ip, &rtt, &proto);
                if (alive == -2) {
                    printf("^C (Scan aborted at .%d)\n", h);
                    break;
                } else if (alive == 1) {
                    char st[24];
                    snprintf(st, sizeof(st), "%s (%ums)", proto, rtt);
                    if (!lookup_ip_in_hosts(target_ip, host_name, sizeof(host_name))) {
                        strcpy(host_name, "-");
                    }
                    print_arp_row(target_ip, "<dynamic>", st, host_name);
                    found_count++;
                }
            }
            printf("----------------------------------------------------------------------\n");
            printf("Subnet scan complete (%s.%d-%d): %d active host(s) discovered.\n",
                   prefix, scan_start, scan_end, found_count);
        }
    } else {
        scan_hosts_file(sv, local_ip, gateway_ip);
        printf("======================================================================\n");
    }

    cleanup:
    deinit_esp(sv);
    uart1_irq_restore();
    mos_uclose();
    return exit_code;
}
