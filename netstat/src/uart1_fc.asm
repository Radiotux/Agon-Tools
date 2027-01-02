    .assume adl=1
    .section .text

; Port C Registers (eZ80F92)
.equ PC_DR,         0x9E
.equ PC_DDR,        0x9F
.equ PC_ALT1,       0xA0
.equ PC_ALT2,       0xA1

; UART1 Registers (eZ80F92)
.equ UART1_RBR,     0xD0    ; Receive Buffer Register (Read)
.equ UART1_THR,     0xD0    ; Transmit Holding Register (Write)
.equ UART1_LSR,     0xD5    ; Line Status Register

; Bit Masks
.equ BIT_RTS,       0x04    ; PC2 (Output, active low)
.equ BIT_CTS,       0x08    ; PC3 (Input, active low)
.equ LSR_DR,        0x01    ; Data Ready bit in UART1_LSR
.equ LSR_THRE,      0x20    ; Transmit Holding Register Empty bit

    .global _uart1_fc_init
    .global _uart1_fc_deinit
    .global _uart1_rts_on
    .global _uart1_rts_off
    .global _uart1_putc_fc
    .global _uart1_kbhit
    .global _uart1_getc_fc
    .global _uart1_read_exact_fc

; ---------------------------------------------------------------------------
; void uart1_fc_init(void)
; Configures PC2 (/RTS) as output (asserted low = ready) and PC3 (/CTS) as input
; ---------------------------------------------------------------------------
_uart1_fc_init:
    in0     a, (PC_ALT1)
    and     ~(BIT_RTS | BIT_CTS)
    out0    (PC_ALT1), a

    in0     a, (PC_ALT2)
    and     ~(BIT_RTS | BIT_CTS)
    out0    (PC_ALT2), a

    ; Start with PC2 (/RTS) LOW (0 = Ready to receive)
    in0     a, (PC_DR)
    and     ~BIT_RTS
    out0    (PC_DR), a

    ; PC_DDR: bit=0 is OUTPUT (PC2), bit=1 is INPUT (PC3)
    in0     a, (PC_DDR)
    and     ~BIT_RTS
    or      BIT_CTS
    out0    (PC_DDR), a
    ret

; ---------------------------------------------------------------------------
; void uart1_fc_deinit(void)
; Restores PC2 and PC3 to high-impedance inputs (default MOS state)
; ---------------------------------------------------------------------------
_uart1_fc_deinit:
    in0     a, (PC_DDR)
    or      BIT_RTS | BIT_CTS
    out0    (PC_DDR), a
    ret
; ---------------------------------------------------------------------------
; void uart1_rts_on(void) -> Pulls PC2 LOW (0 = Ready to receive)
; ---------------------------------------------------------------------------
_uart1_rts_on:
    in0     a, (PC_DR)
    and     ~BIT_RTS
    out0    (PC_DR), a
    ret

; ---------------------------------------------------------------------------
; void uart1_rts_off(void) -> Sets PC2 HIGH (1 = Pause remote transmitter)
; ---------------------------------------------------------------------------
_uart1_rts_off:
    in0     a, (PC_DR)
    or      BIT_RTS
    out0    (PC_DR), a
    ret

; ---------------------------------------------------------------------------
; void uart1_putc_fc(uint8_t c)
; Waits for /CTS (PC3) == 0 (with safety timeout) and THRE == 1 before sending
; ---------------------------------------------------------------------------
_uart1_putc_fc:
    ld      iy, 0
    add     iy, sp

    ld      bc, 4000            ; Safety timeout (~10 ms at 18.432 MHz)
wait_cts:
    in0     a, (PC_DR)
    and     BIT_CTS
    jr      z, wait_thre
    dec     bc
    ld      a, b
    or      c
    jr      nz, wait_cts

wait_thre:
    in0     a, (UART1_LSR)
    and     LSR_THRE
    jr      z, wait_thre

    ld      a, (iy+3)
    out0    (UART1_THR), a
    ret

; ---------------------------------------------------------------------------
; uint8_t uart1_kbhit(void)
; ---------------------------------------------------------------------------
_uart1_kbhit:
    in0     a, (UART1_LSR)
    and     LSR_DR
    ret

; ---------------------------------------------------------------------------
; uint8_t uart1_getc_fc(void)
; ---------------------------------------------------------------------------
_uart1_getc_fc:
    in0     a, (UART1_RBR)
    ret

; ---------------------------------------------------------------------------
; uint24_t uart1_read_exact_fc(uint8_t *dst, uint24_t len, uint24_t timeout_loops)
; High-speed burst reader with /RTS held LOW during transfer and raised HIGH on exit
; Returns actual bytes read in UHL
; ---------------------------------------------------------------------------
_uart1_read_exact_fc:
    push    ix
    ld      ix, 0
    add     ix, sp

    ld      hl, (ix+6)          ; UHL = *dst
    ld      bc, (ix+9)          ; UBC = len
    ld      de, (ix+12)         ; UDE = timeout_loops

    push    hl                  ; Save start pointer

    ; Assert /RTS (PC2 = 0)
    in0     a, (PC_DR)
    and     ~BIT_RTS
    out0    (PC_DR), a

rx_exact_loop:
    push    hl
    or      a
    sbc     hl, hl
    adc     hl, bc
    pop     hl
    jr      z, rx_exact_done

    in0     a, (UART1_LSR)
    and     LSR_DR
    jr      nz, rx_exact_byte

    dec     de
    push    hl
    or      a
    sbc     hl, hl
    adc     hl, de
    pop     hl
    jr      nz, rx_exact_loop
    jr      rx_exact_done

rx_exact_byte:
    in0     a, (UART1_RBR)
    ld      (hl), a
    inc     hl
    dec     bc
    ld      de, (ix+12)         ; Reload per-byte timeout
    jr      rx_exact_loop

rx_exact_done:
    ; Deassert /RTS (PC2 = 1) immediately so ESP pauses while we parse/write SD
    in0     a, (PC_DR)
    or      BIT_RTS
    out0    (PC_DR), a

    pop     de
    or      a
    sbc     hl, de              ; Return bytes read in UHL

    pop     ix
    ret
