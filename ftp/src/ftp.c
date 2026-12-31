#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <ctype.h>
#include <agon/mos.h>

#define RX_BUF_SIZE   2048
#define DATA_CHUNK    2048
#define MAX_BATCH     64
#define MAX_NAME_LEN  64

static char rx_buf[RX_BUF_SIZE];
static uint8_t data_buf[DATA_CHUNK];
static char batch_list[MAX_BATCH][MAX_NAME_LEN];

/* --- Low-level UART1 Port C Flow Control Routines (uart1_fc.asm) --- */
extern void uart1_fc_init(void);
extern void uart1_fc_deinit(void);
extern void uart1_rts_on(void);
extern void uart1_rts_off(void);
extern void uart1_putc_fc(uint8_t c);
extern uint8_t uart1_kbhit(void);
extern uint8_t uart1_getc_fc(void);
extern uint24_t uart1_read_exact_fc(uint8_t *dst, uint24_t len, uint24_t timeout_loops);

/* --- Wildcard Matcher (* and ?, case-insensitive for FAT32 compatibility) --- */
static bool has_wildcards(const char *s) {
    return (strchr(s, '*') != NULL || strchr(s, '?') != NULL);
}

static bool wildcard_match(const char *pat, const char *str) {
    const char *star = NULL;
    const char *ss = NULL;

    while (*str) {
        if (*pat == '?' || tolower((unsigned char)*pat) == tolower((unsigned char)*str)) {
            pat++;
            str++;
        } else if (*pat == '*') {
            star = pat++;
            ss = str;
        } else if (star) {
            pat = star + 1;
            str = ++ss;
        } else {
            return false;
        }
    }
    while (*pat == '*') pat++;
    return (*pat == '\0');
}

/* --- Non-blocking key helper using official MOS sysvar offsets --- */
static uint8_t poll_key_nb(volatile uint8_t *sv) {
    if (sv[sysvar_vkeydown] != 0) {
        uint8_t k = sv[sysvar_keyascii];
        sv[sysvar_vkeydown] = 0;
        sv[sysvar_keyascii] = 0;
        return k;
    }
    return 0;
}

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
    if (!at_cmd(sv, "AT+CIPMUX=1", "OK", 1000)) return false;
    if (!at_cmd(sv, "AT+CIPRECVMODE=1", "OK", 1000)) return false;
    flush_uart();
    return true;
}

/* --- Passive TCP Primitives --- */

static bool tcp_send(volatile uint8_t *sv, int link, const uint8_t *data, int len) {
    char cmd[32];
    snprintf(cmd, sizeof(cmd), "AT+CIPSEND=%d,%d", link, len);
    if (!at_cmd(sv, cmd, "> ", 1500)) return false;

    for (int i = 0; i < len; i++) {
        uart1_putc_fc(data[i]);
    }
    return at_cmd(sv, NULL, "SEND OK", 3000);
}

static bool tcp_send_str(volatile uint8_t *sv, int link, const char *s) {
    return tcp_send(sv, link, (const uint8_t *)s, (int)strlen(s));
}

static int tcp_pull_data(volatile uint8_t *sv, int link, uint8_t *dst, int max_len) {
    char cmd[32];
    int c, n = 0;

    snprintf(cmd, sizeof(cmd), "AT+CIPRECVDATA=%d,%d", link, max_len);
    send_esp(cmd);
    send_esp("\r\n");

    const char *hdr = "+CIPRECVDATA";
    int hpos = 0;
    char early[24];
    int eidx = 0;

    uart1_rts_on();
    while (hpos < 12) {
        c = uart1_getc_timeout(sv, 300);
        if (c < 0) {
            uart1_rts_off();
            return 0;
        }

        if (eidx < 23) {
            early[eidx++] = (char)c;
            early[eidx] = '\0';
            if (strstr(early, "\r\nOK\r\n") || strstr(early, "ERROR")) {
                uart1_rts_off();
                return 0;
            }
        }

        if (c == hdr[hpos]) {
            hpos++;
        } else {
            hpos = (c == hdr[0]) ? 1 : 0;
        }
    }

    c = uart1_getc_timeout(sv, 200);
    if (c != ',' && c != ':') {
        uart1_rts_off();
        return -1;
    }

    while ((c = uart1_getc_timeout(sv, 200)) >= 0 && c != ':' && c != ',') {
        if (c >= '0' && c <= '9') {
            n = n * 10 + (c - '0');
        }
    }
    if (c != ':' && c != ',') {
        uart1_rts_off();
        return -1;
    }

    if (n > max_len) n = max_len;

    uint24_t got = uart1_read_exact_fc(dst, (uint24_t)n, 150000);
    if ((int)got < n) {
        return -1;
    }

    at_cmd(sv, NULL, "OK", 300);
    return n;
}

static int wait_ipd_and_read(volatile uint8_t *sv, int link, uint8_t *dst, int max_len, uint32_t timeout_ms) {
    char tag[16];
    snprintf(tag, sizeof(tag), "+IPD,%d,", link);
    int tag_len = (int)strlen(tag);
    int pos = 0;
    uint32_t start_ms = *(volatile uint32_t *)(sv + 0x00);

    uart1_rts_on();
    while ((*(volatile uint32_t *)(sv + 0x00) - start_ms) < timeout_ms) {
        if (uart1_kbhit()) {
            int c = (int)uart1_getc_fc();
            if (c == tag[pos]) {
                pos++;
                if (pos == tag_len) {
                    int avail = 0;
                    while ((c = uart1_getc_timeout(sv, 200)) >= 0 && c >= '0' && c <= '9') {
                        avail = avail * 10 + (c - '0');
                    }
                    while (c >= 0 && c != '\n') {
                        c = uart1_getc_timeout(sv, 200);
                    }
                    uart1_rts_off();
                    int to_read = (avail > 0 && avail < max_len) ? avail : max_len;
                    return tcp_pull_data(sv, link, dst, to_read);
                }
            } else {
                pos = (c == tag[0]) ? 1 : 0;
            }
        }
    }
    uart1_rts_off();
    return 0;
}

/* --- FTP Protocol Helpers --- */

static int ftp_read_reply(volatile uint8_t *sv, char *out, int max_len, bool show) {
    int n = wait_ipd_and_read(sv, 0, (uint8_t *)out, max_len - 1, 5000);
    if (n > 0) {
        out[n] = '\0';
        if (show) printf("%s", out);
        return atoi(out);
    }
    printf("Timeout waiting for FTP server reply.\n");
    return -1;
}

static bool parse_pasv(const char *reply, char *ip_out, size_t ip_size, uint16_t *port_out) {
    int h1, h2, h3, h4, p1, p2;
    const char *p = strchr(reply, '(');
    if (!p) return false;
    if (sscanf(p + 1, "%d,%d,%d,%d,%d,%d", &h1, &h2, &h3, &h4, &p1, &p2) != 6) {
        return false;
    }
    snprintf(ip_out, ip_size, "%d.%d.%d.%d", h1, h2, h3, h4);
    *port_out = (uint16_t)((p1 << 8) | p2);
    return true;
}

static bool ftp_open_data(volatile uint8_t *sv) {
    char line[256];
    char data_ip[32];
    uint16_t data_port;

    at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
    flush_uart();

    if (!tcp_send_str(sv, 0, "PASV\r\n")) return false;
    if (ftp_read_reply(sv, line, sizeof(line), false) != 227) {
        printf("PASV error: %s\n", line);
        return false;
    }
    if (!parse_pasv(line, data_ip, sizeof(data_ip), &data_port)) {
        printf("Error parsing PASV response.\n");
        return false;
    }

    snprintf(line, sizeof(line), "AT+CIPSTART=1,\"TCP\",\"%s\",%u", data_ip, data_port);
    if (!at_cmd(sv, line, "OK", 3000)) {
        printf("Error opening data channel (%s:%u).\n", data_ip, data_port);
        return false;
    }
    return true;
}

static void get_links_pending(volatile uint8_t *sv, int *l0_out, int *l1_out) {
    int l0 = 0, l1 = 0;
    *l0_out = 0;
    *l1_out = 0;
    if (!at_cmd(sv, "AT+CIPRECVLEN?", "OK", 400)) return;
    const char *p = strstr(rx_buf, "+CIPRECVLEN:");
    if (!p) return;
    if (sscanf(p + 12, "%d,%d", &l0, &l1) >= 2) {
        *l0_out = l0;
        *l1_out = l1;
    }
}
/* --- User Commands (ls, get, put, batch wildcards) --- */

static void do_ls(volatile uint8_t *sv, const char *arg) {
    char cmd[256];
    char line[256] = {0};

    if (!ftp_open_data(sv)) return;

    if (arg && *arg) {
        snprintf(cmd, sizeof(cmd), "LIST %s\r\n", arg);
    } else {
        snprintf(cmd, sizeof(cmd), "LIST\r\n");
    }

    if (!tcp_send_str(sv, 0, cmd)) return;
    wait_ms(150);
    flush_uart();

    int n0 = tcp_pull_data(sv, 0, (uint8_t *)line, sizeof(line) - 1);
    if (n0 > 0) {
        line[n0] = '\0';
        int code = atoi(line);
        if (code != 125 && code != 150) {
            printf("%s", line);
            at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
            return;
        }
    }

    bool got_226 = (strstr(line, "226") != NULL);
    uint32_t last_rx_ms = *(volatile uint32_t *)(sv + 0x00);

    while (1) {
        flush_uart();
        int l0 = 0, l1 = 0;
        get_links_pending(sv, &l0, &l1);

        if (l1 > 0) {
            int to_read = (l1 > DATA_CHUNK - 1) ? (DATA_CHUNK - 1) : l1;
            int n = tcp_pull_data(sv, 1, data_buf, to_read);
            if (n > 0) {
                data_buf[n] = '\0';
                printf("%s", (char *)data_buf);
                last_rx_ms = *(volatile uint32_t *)(sv + 0x00);
                continue;
            }
        }

        if (l1 < 0 || (l1 == 0 && (l0 > 0 || got_226))) break;

        if ((*(volatile uint32_t *)(sv + 0x00) - last_rx_ms) > 5000) {
            printf("\nWarning: timeout waiting for directory listing.\n");
            break;
        }

        wait_ms(10);
    }

    at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
    if (!got_226) {
        for (int tries = 0; tries < 20; tries++) {
            wait_ms(30);
            flush_uart();
            n0 = tcp_pull_data(sv, 0, (uint8_t *)line, sizeof(line) - 1);
            if (n0 > 0) {
                line[n0] = '\0';
                break;
            }
        }
    }
}

static void do_get(volatile uint8_t *sv, const char *filename) {
    char cmd[256];
    char line[256];

    if (!filename || !*filename) {
        printf("Usage: get <filename>\n");
        return;
    }

    const char *local_name = strrchr(filename, '/');
    local_name = local_name ? (local_name + 1) : filename;

    tcp_send_str(sv, 0, "TYPE I\r\n");
    ftp_read_reply(sv, line, sizeof(line), false);

    if (!ftp_open_data(sv)) return;

    snprintf(cmd, sizeof(cmd), "RETR %s\r\n", filename);
    if (!tcp_send_str(sv, 0, cmd)) return;

    int code = ftp_read_reply(sv, line, sizeof(line), true);
    if (code != 125 && code != 150) {
        at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
        return;
    }

    bool got_226 = (strstr(line, "226") != NULL);

    uint8_t fh = mos_fopen(local_name, FA_WRITE | FA_CREATE_ALWAYS);
    if (!fh) {
        printf("Error creating '%s' on SD card.\n", local_name);
        at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
        return;
    }

    uint32_t t_start = *(volatile uint32_t *)(sv + 0x00);
    uint32_t last_rx_ms = t_start;
    uint32_t total_bytes = 0;

    while (1) {
        flush_uart();
        int l0 = 0, l1 = 0;
        get_links_pending(sv, &l0, &l1);

        if (l1 > 0) {
            int to_read = (l1 > DATA_CHUNK) ? DATA_CHUNK : l1;
            int n = tcp_pull_data(sv, 1, data_buf, to_read);
            if (n > 0) {
                /* /RTS is already HIGH here, so ESP is safely paused during SD write */
                mos_fwrite(fh, (char *)data_buf, n);
                total_bytes += (uint32_t)n;
                last_rx_ms = *(volatile uint32_t *)(sv + 0x00);
                printf("\rReceived: %lu bytes", (unsigned long)total_bytes);
                continue;
            }
        }

        if (l1 < 0 || (l1 == 0 && l0 > 0)) break;

        if ((*(volatile uint32_t *)(sv + 0x00) - last_rx_ms) > 8000) {
            printf("\nWarning: network timeout waiting for data.");
            break;
        }

        wait_ms(5);
    }

    mos_fclose(fh);
    at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);

    uint32_t elapsed_ms = *(volatile uint32_t *)(sv + 0x00) - t_start;
    if (elapsed_ms == 0) elapsed_ms = 1;
    float kbps = ((float)total_bytes / 1024.0f) / ((float)elapsed_ms / 1000.0f);

    printf("\nSaved '%s': %lu bytes (%.2f KB/s)\n",
           local_name, (unsigned long)total_bytes, kbps);

    if (!got_226) {
        for (int tries = 0; tries < 20; tries++) {
            wait_ms(30);
            flush_uart();
            int n0 = tcp_pull_data(sv, 0, (uint8_t *)line, sizeof(line) - 1);
            if (n0 > 0) {
                line[n0] = '\0';
                printf("%s", line);
                break;
            }
        }
    }
}

static void do_put(volatile uint8_t *sv, const char *filename) {
    char cmd[256];
    char line[256];

    if (!filename || !*filename) {
        printf("Usage: put <filename>\n");
        return;
    }

    uint8_t fh = mos_fopen(filename, FA_READ);
    if (!fh) {
        printf("Error opening '%s' on SD card.\n", filename);
        return;
    }

    const char *remote_name = strrchr(filename, '/');
    remote_name = remote_name ? (remote_name + 1) : filename;

    tcp_send_str(sv, 0, "TYPE I\r\n");
    ftp_read_reply(sv, line, sizeof(line), false);

    if (!ftp_open_data(sv)) {
        mos_fclose(fh);
        return;
    }

    snprintf(cmd, sizeof(cmd), "STOR %s\r\n", remote_name);
    if (!tcp_send_str(sv, 0, cmd)) {
        mos_fclose(fh);
        return;
    }

    int code = ftp_read_reply(sv, line, sizeof(line), true);
    if (code != 125 && code != 150) {
        mos_fclose(fh);
        at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
        return;
    }

    uint32_t t_start = *(volatile uint32_t *)(sv + 0x00);
    uint32_t total_bytes = 0;

    while (!mos_feof(fh)) {
        uint24_t n = mos_fread(fh, (char *)data_buf, DATA_CHUNK);
        if (n == 0) break;
        if (!tcp_send(sv, 1, data_buf, (int)n)) {
            printf("\nError sending data block.\n");
            break;
        }
        total_bytes += (uint32_t)n;
        printf("\rSent: %lu bytes", (unsigned long)total_bytes);
    }

    mos_fclose(fh);
    at_cmd(sv, "AT+CIPCLOSE=1", "OK", 800);

    uint32_t elapsed_ms = *(volatile uint32_t *)(sv + 0x00) - t_start;
    if (elapsed_ms == 0) elapsed_ms = 1;
    float kbps = ((float)total_bytes / 1024.0f) / ((float)elapsed_ms / 1000.0f);

    printf("\nUploaded '%s': %lu bytes (%.2f KB/s)\n",
           remote_name, (unsigned long)total_bytes, kbps);

    for (int tries = 0; tries < 25; tries++) {
        wait_ms(30);
        flush_uart();
        int n0 = tcp_pull_data(sv, 0, (uint8_t *)line, sizeof(line) - 1);
        if (n0 > 0) {
            line[n0] = '\0';
            printf("%s", line);
            break;
        }
    }
}

/* Batch download via NLST + wildcard matching (press ESC to abort batch) */
static void do_mget(volatile uint8_t *sv, const char *pattern) {
    char line[256] = {0};
    char entry[MAX_NAME_LEN];
    int epos = 0;
    int count = 0;

    if (!ftp_open_data(sv)) return;

    if (!tcp_send_str(sv, 0, "NLST\r\n")) return;
    wait_ms(150);
    flush_uart();

    int n0 = tcp_pull_data(sv, 0, (uint8_t *)line, sizeof(line) - 1);
    if (n0 > 0) {
        line[n0] = '\0';
        int code = atoi(line);
        if (code != 125 && code != 150) {
            printf("%s", line);
            at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
            return;
        }
    }

    bool got_226 = (strstr(line, "226") != NULL);
    uint32_t last_rx_ms = *(volatile uint32_t *)(sv + 0x00);

    while (1) {
        flush_uart();
        int l0 = 0, l1 = 0;
        get_links_pending(sv, &l0, &l1);

        if (l1 > 0) {
            int to_read = (l1 > DATA_CHUNK) ? DATA_CHUNK : l1;
            int n = tcp_pull_data(sv, 1, data_buf, to_read);
            if (n > 0) {
                for (int i = 0; i < n; i++) {
                    char ch = (char)data_buf[i];
                    if (ch == '\r' || ch == '\n') {
                        if (epos > 0) {
                            entry[epos] = '\0';
                            const char *base = strrchr(entry, '/');
                            base = base ? (base + 1) : entry;
                            if (strcmp(base, ".") != 0 && strcmp(base, "..") != 0 &&
                                wildcard_match(pattern, base) && count < MAX_BATCH) {
                                strncpy(batch_list[count], base, MAX_NAME_LEN - 1);
                            batch_list[count][MAX_NAME_LEN - 1] = '\0';
                            count++;
                                }
                                epos = 0;
                        }
                    } else if (epos < MAX_NAME_LEN - 1) {
                        entry[epos++] = ch;
                    }
                }
                last_rx_ms = *(volatile uint32_t *)(sv + 0x00);
                continue;
            }
        }

        if (l1 < 0 || (l1 == 0 && (l0 > 0 || got_226))) break;
        if ((*(volatile uint32_t *)(sv + 0x00) - last_rx_ms) > 5000) break;
        wait_ms(10);
    }

    if (epos > 0) {
        entry[epos] = '\0';
        const char *base = strrchr(entry, '/');
        base = base ? (base + 1) : entry;
        if (wildcard_match(pattern, base) && count < MAX_BATCH) {
            strncpy(batch_list[count], base, MAX_NAME_LEN - 1);
            batch_list[count][MAX_NAME_LEN - 1] = '\0';
            count++;
        }
    }

    at_cmd(sv, "AT+CIPCLOSE=1", "OK", 300);
    if (!got_226) {
        for (int tries = 0; tries < 20; tries++) {
            wait_ms(30);
            flush_uart();
            n0 = tcp_pull_data(sv, 0, (uint8_t *)line, sizeof(line) - 1);
            if (n0 > 0) break;
        }
    }

    if (count == 0) {
        printf("No remote files matching '%s'.\n", pattern);
        return;
    }

    printf("Found %d matching file(s). Starting download (ESC to abort)...\n", count);
    for (int i = 0; i < count; i++) {
        if (poll_key_nb(sv) == 0x1B) {
            printf("Batch download aborted by user.\n");
            break;
        }
        printf("[%d/%d] Retrieving %s...\n", i + 1, count, batch_list[i]);
        do_get(sv, batch_list[i]);
    }
}

/* Batch upload via local SD directory scan + wildcard matching (press ESC to abort) */
static void do_mput(volatile uint8_t *sv, const char *pattern) {
    DIR dir;
    FILINFO fno;
    int count = 0;

    if (ffs_dopen(&dir, ".") != FR_OK) {
        printf("Error opening local SD directory.\n");
        return;
    }

    while (ffs_dread(&dir, &fno) == FR_OK && fno.fname[0] != '\0') {
        if (fno.fattrib & AM_DIR) continue;
        if (wildcard_match(pattern, fno.fname) && count < MAX_BATCH) {
            strncpy(batch_list[count], fno.fname, MAX_NAME_LEN - 1);
            batch_list[count][MAX_NAME_LEN - 1] = '\0';
            count++;
        }
    }
    ffs_dclose(&dir);

    if (count == 0) {
        printf("No local files matching '%s'.\n", pattern);
        return;
    }

    printf("Found %d matching local file(s). Starting upload (ESC to abort)...\n", count);
    for (int i = 0; i < count; i++) {
        if (poll_key_nb(sv) == 0x1B) {
            printf("Batch upload aborted by user.\n");
            break;
        }
        printf("[%d/%d] Uploading %s...\n", i + 1, count, batch_list[i]);
        do_put(sv, batch_list[i]);
    }
}
/* --- Input & Keep-Alive Management --- */

static void read_input_line(char *buf, size_t max_len) {
    if (fgets(buf, (int)max_len, stdin) == NULL) {
        buf[0] = '\0';
        return;
    }
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n' || buf[len - 1] == ' ')) {
        buf[--len] = '\0';
    }
}

static bool is_link0_connected(volatile uint8_t *sv) {
    if (!at_cmd(sv, "AT+CIPSTATUS", "OK", 500)) return false;
    return (strstr(rx_buf, "+CIPSTATUS:0,") != NULL);
}

static bool read_input_line_keepalive(volatile uint8_t *sv, char *buf, size_t max_len) {
    size_t pos = 0;
    uint32_t last_activity_ms = *(volatile uint32_t *)(sv + 0x00);
    const uint32_t KEEPALIVE_INTERVAL_MS = 45000UL;

    buf[0] = '\0';

    while (1) {
        uint8_t key = poll_key_nb(sv);
        if (key != 0) {
            last_activity_ms = *(volatile uint32_t *)(sv + 0x00);

            if (key == '\r' || key == '\n') {
                printf("\n");
                buf[pos] = '\0';
                while (pos > 0 && buf[pos - 1] == ' ') {
                    buf[--pos] = '\0';
                }
                return true;
            } else if (key == 0x08 || key == 0x7F) {
                if (pos > 0) {
                    pos--;
                    buf[pos] = '\0';
                    printf("\b \b");
                    fflush(stdout);
                }
            } else if (key >= 32 && key < 127) {
                if (pos < max_len - 1) {
                    buf[pos++] = (char)key;
                    buf[pos] = '\0';
                    putchar((char)key);
                    fflush(stdout);
                }
            }
        }

        /* Check for asynchronous server disconnect while idle */
        uart1_rts_on();
        if (uart1_kbhit()) {
            char async_buf[64];
            int aidx = 0;
            uint32_t t0 = *(volatile uint32_t *)(sv + 0x00);
            while (aidx < (int)sizeof(async_buf) - 1 && (*(volatile uint32_t *)(sv + 0x00) - t0) < 50) {
                if (uart1_kbhit()) {
                    async_buf[aidx++] = (char)uart1_getc_fc();
                    async_buf[aidx] = '\0';
                }
            }
            uart1_rts_off();
            if (strstr(async_buf, "CLOSED") || strstr(async_buf, "421")) {
                printf("\n[Server closed control connection while idle]\n");
                return false;
            }
        }
        uart1_rts_off();

        /* Periodic NOOP keep-alive to prevent server inactivity timeout */
        uint32_t now_ms = *(volatile uint32_t *)(sv + 0x00);
        if ((now_ms - last_activity_ms) >= KEEPALIVE_INTERVAL_MS) {
            char reply[128];
            if (!is_link0_connected(sv) || !tcp_send_str(sv, 0, "NOOP\r\n")) {
                printf("\n[Connection lost while idle]\n");
                return false;
            }
            int code = ftp_read_reply(sv, reply, sizeof(reply), false);
            if (code != 200) {
                printf("\n[Server closed session: %s]\n", reply);
                return false;
            }
            last_activity_ms = *(volatile uint32_t *)(sv + 0x00);
        }
    }
}

static void print_help(void) {
    printf("Commands:\n");
    printf("  ls [path]        - List remote directory\n");
    printf("  lls              - List local SD card directory\n");
    printf("  cd <dir>         - Change remote directory (cd .. to go up)\n");
    printf("  pwd              - Show current remote directory\n");
    printf("  lcd <dir>        - Change local SD card directory\n");
    printf("  get <file|pat>   - Download file(s) to SD card (supports * and ?)\n");
    printf("  put <file|pat>   - Upload file(s) from SD card (supports * and ?)\n");
    printf("  quit             - Disconnect and exit\n");
}

int main(int argc, char *argv[]) {
    char host[128];
    int port = 21;
    char line[256];
    char user[64];
    char pass[64];
    UART settings;

    if (argc < 2) {
        printf("Usage: ftp <host[:port]> [port]\n");
        printf("Example: ftp 127.0.0.1:2121\n");
        return 0;
    }

    strncpy(host, argv[1], sizeof(host) - 1);
    host[sizeof(host) - 1] = '\0';

    char *colon = strchr(host, ':');
    if (colon) {
        *colon = '\0';
        port = atoi(colon + 1);
    } else if (argc >= 3) {
        port = atoi(argv[2]);
    }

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

    printf("Initializing Wi-Fi module (Hardware Flow Control)...\n");
    if (!init_esp(sv)) {
        at_cmd(sv, "AT+UART_CUR=115200,8,1,0,0", "OK", 500);
        uart1_fc_deinit();
        flush_uart();
        mos_uclose();
        printf("Error: ESP module not responding.\n");
        return 1;
    }

    printf("Connecting to %s:%d...\n", host, port);
    snprintf(line, sizeof(line), "AT+CIPSTART=0,\"TCP\",\"%s\",%d", host, port);
    if (!at_cmd(sv, line, "0,CONNECT", 4000)) {
        printf("Error: Could not connect to %s:%d\n", host, port);
        goto cleanup;
    }

    if (ftp_read_reply(sv, line, sizeof(line), true) != 220) goto cleanup;

    printf("Username (Enter = anonymous): ");
    read_input_line(user, sizeof(user));
    if (user[0] == '\0') strcpy(user, "anonymous");

    snprintf(line, sizeof(line), "USER %s\r\n", user);
    if (!tcp_send_str(sv, 0, line)) goto cleanup;
    int code = ftp_read_reply(sv, line, sizeof(line), true);

    if (code == 331) {
        printf("Password: ");
        read_input_line(pass, sizeof(pass));
        if (pass[0] == '\0') strcpy(pass, "agon@local");

        snprintf(line, sizeof(line), "PASS %s\r\n", pass);
        if (!tcp_send_str(sv, 0, line)) goto cleanup;
        code = ftp_read_reply(sv, line, sizeof(line), true);
    }

    if (code != 230) {
        printf("Authentication failed.\n");
        goto cleanup;
    }

    tcp_send_str(sv, 0, "TYPE I\r\n");
    ftp_read_reply(sv, line, sizeof(line), false);

    print_help();
    while (1) {
        printf("ftp> ");
        fflush(stdout);
        if (!read_input_line_keepalive(sv, line, sizeof(line))) {
            break;
        }
        if (line[0] == '\0') continue;

        if (strcmp(line, "quit") == 0 || strcmp(line, "bye") == 0 || strcmp(line, "exit") == 0) {
            tcp_send_str(sv, 0, "QUIT\r\n");
            ftp_read_reply(sv, line, sizeof(line), true);
            break;
        } else if (strcmp(line, "help") == 0 || strcmp(line, "?") == 0) {
            print_help();
        } else if (strncmp(line, "ls", 2) == 0 && (line[2] == '\0' || line[2] == ' ')) {
            do_ls(sv, (line[2] == ' ') ? (line + 3) : NULL);
        } else if (strcmp(line, "dir") == 0) {
            do_ls(sv, NULL);
        } else if (strcmp(line, "lls") == 0 || strcmp(line, "ldir") == 0) {
            mos_oscli("dir", NULL, 0);
        } else if (strcmp(line, "pwd") == 0) {
            tcp_send_str(sv, 0, "PWD\r\n");
            ftp_read_reply(sv, line, sizeof(line), true);
        } else if (strncmp(line, "cd ", 3) == 0) {
            char cmd[256];
            snprintf(cmd, sizeof(cmd), "CWD %s\r\n", line + 3);
            tcp_send_str(sv, 0, cmd);
            ftp_read_reply(sv, line, sizeof(line), true);
        } else if (strncmp(line, "lcd ", 4) == 0) {
            if (mos_cd(line + 4) == 0) {
                printf("Local directory: %s\n", line + 4);
            } else {
                printf("Error changing local directory: %s\n", line + 4);
            }
        } else if (strncmp(line, "get ", 4) == 0) {
            const char *arg = line + 4;
            if (has_wildcards(arg)) {
                do_mget(sv, arg);
            } else {
                do_get(sv, arg);
            }
        } else if (strncmp(line, "put ", 4) == 0) {
            const char *arg = line + 4;
            if (has_wildcards(arg)) {
                do_mput(sv, arg);
            } else {
                do_put(sv, arg);
            }
        } else {
            printf("Unknown command. Type 'help'.\n");
        }
    }

    cleanup:
    at_cmd(sv, "AT+CIPCLOSE=5", "OK", 1000);
    at_cmd(sv, "AT+UART_CUR=115200,8,1,0,0", "OK", 800);
    flush_uart();
    uart1_fc_deinit();
    mos_uclose();
    return 0;
}
