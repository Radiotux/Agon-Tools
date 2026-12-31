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
    .global _uart1_rts_on
    .global _uart1_rts_off
    .global _uart1_putc_fc
    .global _uart1_read_block_fc
    .global _uart1_kbhit
    .global _uart1_getc_fc

; ---------------------------------------------------------------------------
; void uart1_fc_init(void)
; Configures PC2 (/RTS) as output (high = paused initially) and PC3 (/CTS) as input
; ---------------------------------------------------------------------------
_uart1_fc_init:
    ; Set pure GPIO mode on PC2 and PC3 (ALT1=0, ALT2=0)
    in0     a, (PC_ALT1)
    and     ~(BIT_RTS | BIT_CTS)
    out0    (PC_ALT1), a

    in0     a, (PC_ALT2)
    and     ~(BIT_RTS | BIT_CTS)
    out0    (PC_ALT2), a

    ; Set PC2 (/RTS) HIGH (1 = not ready) before enabling output driver
    in0     a, (PC_DR)
    or      BIT_RTS
    out0    (PC_DR), a

    ; PC_DDR: bit=0 is OUTPUT (PC2), bit=1 is INPUT (PC3)
    in0     a, (PC_DDR)
    and     ~BIT_RTS
    or      BIT_CTS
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

    ld      bc, 2000            ; Safety timeout (~5-8 ms at 18.432 MHz)
wait_cts:
    in0     a, (PC_DR)
    and     BIT_CTS
    jr      z, wait_thre        ; If PC3 == 0 (CTS asserted), proceed to send
    dec     bc
    ld      a, b
    or      c
    jr      nz, wait_cts        ; Keep waiting while BC != 0

wait_thre:
    in0     a, (UART1_LSR)
    and     LSR_THRE
    jr      z, wait_thre        ; Wait until TX Holding Register is empty

    ld      a, (iy+3)           ; First argument (uint8_t c) at SP+3
    out0    (UART1_THR), a
    ret

; ---------------------------------------------------------------------------
; uint24_t uart1_read_block_fc(uint8_t *buf, uint24_t max_len, uint24_t timeout_loops)
; Asserts /RTS, reads up to max_len bytes or timeout, deasserts /RTS and drains FIFO
; Returns total bytes read in UHL
; ---------------------------------------------------------------------------
_uart1_read_block_fc:
    push    ix
    ld      ix, 0
    add     ix, sp

    ld      hl, (ix+6)          ; UHL = *buf pointer (24-bit)
    ld      bc, (ix+9)          ; UBC = max_len (24-bit)
    ld      de, (ix+12)         ; UDE = timeout_loops (24-bit)

    push    hl                  ; Save buffer start address to compute length later

    ; Assert /RTS (PC2 = 0) to allow ESP module to transmit
    in0     a, (PC_DR)
    and     ~BIT_RTS
    out0    (PC_DR), a

read_loop:
    ; Check if UBC == 0 (buffer full)
    push    hl
    or      a                   ; Clear Carry
    sbc     hl, hl              ; UHL = 0
    adc     hl, bc              ; Z=1 if UBC == 0
    pop     hl
    jr      z, stop_rx

    ; Check if data is available in UART1_LSR
    in0     a, (UART1_LSR)
    and     LSR_DR
    jr      nz, got_byte

    ; Decrement timeout counter (UDE)
    dec     de
    push    hl
    or      a
    sbc     hl, hl
    adc     hl, de
    pop     hl
    jr      nz, read_loop
    jr      stop_rx             ; Timeout reached

got_byte:
    in0     a, (UART1_RBR)      ; Read byte from FIFO
    ld      (hl), a             ; Store in *buf
    inc     hl                  ; buf++
    dec     bc                  ; max_len--
    ld      de, (ix+12)         ; Reload timeout after valid byte
    jr      read_loop

stop_rx:
    ; Deassert /RTS (PC2 = 1) immediately to pause remote transmitter
    in0     a, (PC_DR)
    or      BIT_RTS
    out0    (PC_DR), a

    ; Short drain loop for 1-2 bytes still in transit after raising /RTS
    ld      b, 32               ; Brief guard window (~100 us at 18.432 MHz)
drain_loop:
    in0     a, (UART1_LSR)
    and     LSR_DR
    jr      z, drain_wait
    in0     a, (UART1_RBR)
    ld      (hl), a
    inc     hl
drain_wait:
    djnz    drain_loop

    ; Calculate total bytes read: UHL (current) - UDE (start)
    pop     de
    or      a
    sbc     hl, de              ; Result stored in UHL

    pop     ix
    ret

; ---------------------------------------------------------------------------
; uint8_t uart1_kbhit(void)
; Returns non-zero in A if at least one byte is waiting in UART1_RBR, else 0
; ---------------------------------------------------------------------------
_uart1_kbhit:
    in0     a, (UART1_LSR)
    and     LSR_DR
    ret

; ---------------------------------------------------------------------------
; uint8_t uart1_getc_fc(void)
; Reads a single byte from UART1_RBR (assumes uart1_kbhit() returned non-zero)
; ---------------------------------------------------------------------------
_uart1_getc_fc:
    in0     a, (UART1_RBR)
    ret
