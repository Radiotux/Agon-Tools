# nslookup (ESP-12S/F Hardware Flow Control Edition)

DNS resolution and local hosts lookup utility for the Agon Light / Agon Light 2 microcomputer, adapted for ESP-12S / ESP-12F / ESP-07 modules using active RTS/CTS hardware flow control on Port C (PC2 / PC3).

## Key Improvements
- Hybrid Local & Remote Resolution: Checks /Mos/hosts first for instant 0 ms forward (alias to IP) and reverse (IP to alias) lookups before querying remote DNS.
- Active Gateway DNS Detection: Queries AT+CIPDNS? and AT+CIPSTA? to display the actual active DNS server IP.
- Hardware Flow Control (uart1_fc.asm): Uses eZ80 Port C lines (PC2 = /RTS1, PC3 = /CTS1) with UART1_IER isolation and clean restoration on exit.
- Query Timing: Measures and displays real DNS resolution latency in milliseconds.

## Hardware Requirements & Wiring

Requires an **ESP-12S** (recommended) or **ESP-12F/07** running standard Espressif AT firmware (`115200 bps, 8N1`) wired to Agon's **Port C** GPIO header:

![Agon Light 2 to ESP-12S Wi-Fi Hardware Flow Control Wiring Diagram](https://github.com/Radiotux/Agon-Tools/raw/main/esp12-test/preview.jpeg)

*(For users with standard ESP-01/01S modules without RTS/CTS pins, please use the software-timed version in [Radiotux/Agon-Software](https://github.com/Radiotux/Agon-Software)).*

## Compilation

Build using the AgonDev toolchain from the nslookup/ directory:

make clean && make

Copy the resulting binary bin/nslookup.bin into your /Bin/ directory on the Agon microSD card.

## Usage

nslookup <domain_name | host_alias | ip_address>

Examples:
*nslookup www.google.cl
*nslookup laptop
*nslookup 192.168.0.1


