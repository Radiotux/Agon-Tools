#include <stdio.h>
#include <stdint.h>
#include <agon/mos.h>

// Low-level eZ80 assembly routines (src/uart1_fc.asm)
extern void uart1_fc_init(void);
extern void uart1_rts_on(void);
extern void uart1_rts_off(void);
extern void uart1_putc_fc(uint8_t c);
extern uint8_t uart1_kbhit(void);
extern uint8_t uart1_getc_fc(void);

void delay_ms(volatile unsigned int ms) {
    while (ms--) {
        for (volatile int i = 0; i < 1500; i++) {
        }
    }
}

void uart1_puts_fc(const char *s) {
    while (*s) {
        uart1_putc_fc((uint8_t)*s++);
    }
}

void test_flow_control(void) {
    printf("--- Starting Hardware Flow Control Test (ESP-12S/F) ---\r\n");

    // 1. Initialize base UART1 baud rate via MOS (115200 8N1)
    UART p = { .baudRate = 115200, .dataBits = 8, .stopBits = 1, .parity = 0, .flowcontrol = 0 };
    mos_uopen(&p);

    // 2. Initialize Port C flow control pins (PC2 = /RTS1, PC3 = /CTS1)
    uart1_fc_init();
    uart1_rts_on(); // PC2 = 0 (Ready to receive initial response from ESP)
    printf("[Agon]: Port C hardware flow control enabled.\r\n");

    // 3. Enable RTS/CTS flow control on ESP-12S/F AT firmware
    printf("[Agon] -> [ESP]: Enabling RTS/CTS in AT firmware...\r\n");
    uart1_puts_fc("AT+UART_CUR=115200,8,1,0,3\r\n");
    delay_ms(100);

    // Flush "OK" response from previous command
    while (uart1_kbhit()) {
        uart1_getc_fc();
    }

    // 4. Request firmware version info to generate multi-line output
    printf("[Agon] -> [ESP]: Requesting AT+GMR...\r\n");
    uart1_puts_fc("AT+GMR\r\n");

    // 5. Throttled read loop toggling /RTS per byte to verify flow control
    printf("[Agon]: Reading response with 20 ms delay per byte...\r\n\r\n");
    int bytes_read = 0;
    uint24_t timeout = 200000;

    while (bytes_read < 500 && timeout > 0) {
        if (uart1_kbhit()) {
            // Pause ESP transmitter (/RTS = 1) while printing and waiting 20 ms
            uart1_rts_off();

            char c = (char)uart1_getc_fc();
            putchar(c);
            bytes_read++;
            timeout = 200000; // Reset timeout on valid byte

            delay_ms(20);

            // Resume reception (/RTS = 0) for the next byte
            uart1_rts_on();
        } else {
            timeout--;
        }
    }

    uart1_rts_off();
    printf("\r\n\r\n--- Test Finished (%d bytes read) ---\r\n", bytes_read);
}

int main(void) {
    test_flow_control();
    return 0;
}
