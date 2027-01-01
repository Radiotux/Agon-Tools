## ping (ESP-12S/F Hardware Flow Control Edition)

Native network connectivity and round-trip time (RTT) diagnostic utility for the Agon Light / Agon Light 2 microcomputer, specifically adapted for ESP-12S / ESP-12F / ESP-07 Wi-Fi modules using active RTS/CTS hardware flow control on Port C (PC2 / PC3).

Key Improvements over the ESP-01S Version

• Active RTS/CTS Hardware Flow Control (uart1_fc.asm): Uses low-level eZ80 Port C routines (PC2 = /RTS1, PC3 = /CTS1) alongside exclusive UART1 polling (UART1_IER isolation) to prevent RX buffer overflows and eliminate artificial software delays.
• Native ICMP Echo (AT+PING) with Automatic TCP Fallback: Queries the ESP-12S internal LwIP stack via AT+PING for accurate millisecond RTT measurements (+ms and +PING:<ms> formats). If a remote host blocks ICMP or times out, it automatically falls back to TCP connection probing across common standard and classic 8-bit service ports (80, 443, 22, 21, 23, 70, 119, 445, 139).
• Local Hostname Resolution: Supports host aliases defined in /Mos/hosts (e.g., ping router1).
• Clean Hardware Restoration: Automatically disables flow control on the ESP-12S (AT+UART_CUR=115200,8,1,0,0), restores UART1 interrupts, and returns PC2/PC3 to high-impedance input state upon exit or ESC abort.

## Hardware Requirements & Wiring

Requires an ESP-12S (recommended) or ESP-12F/07 running standard Espressif AT firmware (115200 bps, 8N1) wired to Agon's Port C GPIO header:

Agon GPIO	eZ80 Signal	Direction	ESP-12S Pin	ESP Function
3.3V
	Power	→	VCC	3.3V (100–470 µF decoupling cap recommended)
GND
	Ground	\(\leftrightarrow \)	GND	Ground
PC0
	TxD1 (UART1 TX)	→	RXD	UART0 RX
PC1
	RxD1 (UART1 RX)	←	TXD	UART0 TX
PC2
	/RTS1 (Output)	→	GPIO13	CTS (Clear To Send, active low)
PC3
	/CTS1 (Input)	←	GPIO15	RTS (Request To Send, active low)

(For users with standard ESP-01/01S modules without RTS/CTS pins, please use the software-timed version in Radiotux/Agon-Software) https://github.com/Radiotux/Agon-Software

## Compilation

Build using the AgonDev toolchain from the ping/ directory:
make clean && make
Copy the resulting binary bin/ping.bin into your /Bin/ directory on the Agon microSD card.

## Usage

ping <host_or_ip>

## Examples

*ping 192.168.0.1
*ping router1
*ping www.google.cl
*ping www.github.com

## Press ESC at any time to abort the test cleanly.
