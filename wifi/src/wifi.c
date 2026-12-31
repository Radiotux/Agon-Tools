#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>
#include <agon/mos.h>

#define RX_BUF_SIZE  8192
#define MAX_NETWORKS 24
#define MAX_SSID_LEN 64

typedef struct {
    int ecn;
    char ssid[MAX_SSID_LEN];
    int rssi;
    int channel;
} wifi_net_t;

static char rx_buf[RX_BUF_SIZE];
static wifi_net_t nets[MAX_NETWORKS];

/* --- Low-level UART1 Port C Flow Control Routines (uart1_fc.asm) --- */
extern void uart1_fc_init(void);
extern void uart1_fc_deinit(void);
extern void uart1_rts_on(void);
extern void uart1_rts_off(void);
extern void uart1_putc_fc(uint8_t c);
extern uint8_t uart1_kbhit(void);
extern uint8_t uart1_getc_fc(void);

/* --- UART1 Physical Layer (115200 8N1, active RTS/CTS hardware flow control) --- */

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
        if (strstr(rx_buf, "\r\nERROR\r\n") || strstr(rx_buf, "FAIL")) {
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

    send_esp("+++");
    wait_ms(400);
    flush_uart();

    if (!at_cmd(sv, "AT", "OK", 1500)) return false;
    flush_uart();

    /* Enable RTS/CTS flow control on ESP-12S/F (mode 3) */
    if (!at_cmd(sv, "AT+UART_CUR=115200,8,1,0,3", "OK", 1000)) return false;
    flush_uart();

    if (!at_cmd(sv, "ATE0", "OK", 1000)) return false;
    if (!at_cmd(sv, "AT+CWMODE=1", "OK", 1000)) return false;
    /* Disconnect any background AP attempt and let radio settle before first scan */
    at_cmd(sv, "AT+CWQAP", "OK", 1000);
    wait_ms(400);
    flush_uart();
    return true;
}
static void deinit_esp(volatile uint8_t *sv) {
    at_cmd(sv, "ATE1", "OK", 800);
    at_cmd(sv, "AT+UART_CUR=115200,8,1,0,0", "OK", 800);
    wait_ms(200);
    flush_uart();
    uart1_fc_deinit();
}
/* --- Input & Parsing Helpers --- */

static void read_input_line(char *buf, size_t max_len) {
    if (fgets(buf, (int)max_len, stdin) == NULL) {
        buf[0] = '\0';
        return;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n')) {
        buf[--len] = '\0';
    }
}

static const char *ecn_name(int ecn) {
    switch (ecn) {
        case 0: return "OPEN";
        case 1: return "WEP";
        case 2: return "WPA_PSK";
        case 3: return "WPA2_PSK";
        case 4: return "WPA_WPA2";
        case 5: return "WPA2_ENT";
        default: return "UNKNOWN";
    }
}

/* Parse +CWLAP:(ecn,"ssid",rssi,channel) lines from rx_buf */
static int parse_cwlap_results(void) {
    int count = 0;
    const char *p = rx_buf;

    while ((p = strstr(p, "+CWLAP:(")) != NULL && count < MAX_NETWORKS) {
        p += 8;
        int ecn = atoi(p);

        const char *q1 = strchr(p, '"');
        if (!q1) break;
        q1++;

        const char *q2 = strchr(q1, '"');
        if (!q2) break;

        size_t slen = (size_t)(q2 - q1);
        if (slen >= MAX_SSID_LEN) slen = MAX_SSID_LEN - 1;

        if (slen > 0) {
            nets[count].ecn = ecn;
            memcpy(nets[count].ssid, q1, slen);
            nets[count].ssid[slen] = '\0';

            int rssi = 0, ch = 0;
            const char *after_ssid = q2 + 1;
            if (*after_ssid == ',') {
                rssi = atoi(after_ssid + 1);
                const char *ch_comma = strchr(after_ssid + 1, ',');
                if (ch_comma) {
                    ch = atoi(ch_comma + 1);
                }
            }
            nets[count].rssi = rssi;
            nets[count].channel = ch;
            count++;
        }
        p = q2 + 1;
    }
    return count;
}

static int scan_networks(volatile uint8_t *sv) {
    printf("\nScanning nearby Wi-Fi networks (ESC to cancel)...\n");
    flush_uart();

    /* Sort by RSSI and request only ecn, ssid, rssi, channel (mask 15 = 0x0F) */
    at_cmd(sv, "AT+CWLAPOPT=1,15", "OK", 800);
    flush_uart();

    memset(rx_buf, 0, sizeof(rx_buf));
    send_esp("AT+CWLAP\r\n");

    int idx = 0;
    uint32_t start_ticks = *(volatile uint32_t *)(sv + 0x00);
    const uint32_t MAX_SCAN_TICKS = 1440UL; /* 12 seconds at 120 Hz */

    uart1_rts_on();
    while (idx < RX_BUF_SIZE - 1) {
        if (sv[sysvar_vkeydown] != 0 && sv[sysvar_keyascii] == 0x1B) {
            sv[sysvar_vkeydown] = 0;
            sv[sysvar_keyascii] = 0;
            uart1_rts_off();
            printf("Scan cancelled.\n");
            return 0;
        }

        if (uart1_kbhit()) {
            rx_buf[idx++] = (char)uart1_getc_fc();
            rx_buf[idx] = '\0';

            if (idx >= 6 && memcmp(&rx_buf[idx - 6], "\r\nOK\r\n", 6) == 0) {
                uart1_rts_off();
                return parse_cwlap_results();
            }
            if (idx >= 9 && memcmp(&rx_buf[idx - 9], "\r\nERROR\r\n", 9) == 0) {
                uart1_rts_off();
                printf("ESP returned error during scan.\n");
                return 0;
            }
        } else {
            if ((*(volatile uint32_t *)(sv + 0x00) - start_ticks) >= MAX_SCAN_TICKS) {
                break;
            }
        }
    }
    uart1_rts_off();
    return parse_cwlap_results();
}
static void show_ip_info(volatile uint8_t *sv) {
    if (at_cmd(sv, "AT+CIFSR", "OK", 1500)) {
        char *p = strstr(rx_buf, "+CIFSR:STAIP,\"");
        if (p) {
            p += 14;
            char *end = strchr(p, '"');
            if (end) {
                *end = '\0';
                printf("Assigned IP address: %s\n", p);
            }
        }
    }
}

static void print_cwjap_error(void) {
    char *p = strstr(rx_buf, "+CWJAP:");
    if (!p) {
        printf("Connection failed (no response or timeout).\n");
        return;
    }
    int code = atoi(p + 7);
    switch (code) {
        case 1: printf("Connection failed: Connection timeout.\n"); break;
        case 2: printf("Connection failed: Wrong password.\n"); break;
        case 3: printf("Connection failed: Cannot find target AP.\n"); break;
        case 4: printf("Connection failed: Connection failed.\n"); break;
        default: printf("Connection failed (error code %d).\n", code); break;
    }
}

/* Escape quotes/backslashes for AT+CWJAP="ssid","pass" */
static void escape_at_str(const char *src, char *dst, size_t dst_size) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j + 2 < dst_size; i++) {
        if (src[i] == '"' || src[i] == '\\' || src[i] == ',') {
            dst[j++] = '\\';
        }
        dst[j++] = src[i];
    }
    dst[j] = '\0';
}

int main(void) {
    UART settings;
    char input[128];
    char target_ssid[MAX_SSID_LEN];
    char password[128];
    char esc_ssid[140];
    char esc_pass[260];
    char cmd[440];
    int target_ecn = 3;

    volatile uint8_t *sv = (volatile uint8_t *)mos_sysvars();

    settings.baudRate = 115200;
    settings.dataBits = 8;
    settings.stopBits = 1;
    settings.parity = 0;
    settings.flowcontrol = 0;
    settings.eir = 0;

    if (mos_uopen(&settings) != 0) {
        printf("Error: UART1 is locked.\n");
        return 1;
    }

    printf("Agon Wi-Fi Manager (ESP-12S/F Hardware Flow Control)\n");
    if (!init_esp(sv)) {
        deinit_esp(sv);
        mos_uclose();
        printf("Error: ESP module not responding on UART1.\n");
        return 1;
    }

    while (1) {
        int count = scan_networks(sv);
        if (count == 0) {
            printf("No networks found. [R]escan or [Q]uit? ");
            read_input_line(input, sizeof(input));
            if (tolower((unsigned char)input[0]) == 'r') continue;
            goto cleanup;
        }

        printf("\n #  %-32s  %-9s  %4s  %2s\n", "SSID", "SECURITY", "RSSI", "CH");
        printf("---------------------------------------------------------------\n");
        for (int i = 0; i < count; i++) {
            printf("%2d  %-32s  %-9s  %4d  %2d\n",
                   i + 1, nets[i].ssid, ecn_name(nets[i].ecn), nets[i].rssi, nets[i].channel);
        }
        printf(" 0  [Enter hidden SSID manually]\n");
        printf(" R  [Rescan networks]   |   Q  [Quit]\n");

        printf("\nSelect network number (or R/Q): ");
        read_input_line(input, sizeof(input));

        if (input[0] == '\0') continue;
        if (tolower((unsigned char)input[0]) == 'q') goto cleanup;
        if (tolower((unsigned char)input[0]) == 'r') continue;

        int sel = atoi(input);
        if (sel == 0 && input[0] == '0') {
            printf("Enter hidden SSID: ");
            read_input_line(target_ssid, sizeof(target_ssid));
            if (target_ssid[0] == '\0') continue;
            target_ecn = 3;
        } else if (sel >= 1 && sel <= count) {
            strcpy(target_ssid, nets[sel - 1].ssid);
            target_ecn = nets[sel - 1].ecn;
        } else {
            printf("Invalid selection.\n");
            continue;
        }

        /* Password & connection retry loop for the chosen SSID */
        while (1) {
            if (target_ecn == 0) {
                password[0] = '\0';
            } else {
                printf("Password for '%s': ", target_ssid);
                read_input_line(password, sizeof(password));
            }

            escape_at_str(target_ssid, esc_ssid, sizeof(esc_ssid));
            escape_at_str(password, esc_pass, sizeof(esc_pass));
            snprintf(cmd, sizeof(cmd), "AT+CWJAP=\"%s\",\"%s\"", esc_ssid, esc_pass);

            printf("Connecting to '%s'...\n", target_ssid);
            if (at_cmd(sv, cmd, "WIFI GOT IP", 15000) || at_cmd(sv, NULL, "OK", 3000)) {
                printf("Successfully connected to '%s'!\n", target_ssid);
                show_ip_info(sv);

                /* Restore factory AT defaults (echo ON + no flow control) and settle */
                at_cmd(sv, "ATE1", "OK", 800);
                at_cmd(sv, "AT+UART_CUR=115200,8,1,0,0", "OK", 800);
                wait_ms(300);
                flush_uart();
                uart1_fc_deinit();
                mos_uclose();
                return 0;
            }

            print_cwjap_error();
            printf("\nOptions: [R]etry password  |  [C]hoose another network  |  [Q]uit: ");
            read_input_line(input, sizeof(input));
            char opt = (char)tolower((unsigned char)input[0]);

            if (opt == 'r') {
                continue;
            } else if (opt == 'c') {
                break;
            } else {
                goto cleanup;
            }
        }
    }

    cleanup:
    deinit_esp(sv);
    mos_uclose();
    return 0;
}
