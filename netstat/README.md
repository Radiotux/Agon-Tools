# netstat (ESP-12S/F Hardware Flow Control Edition)

Network link status and active TCP/UDP socket monitor for the Agon Light / Agon Light 2 microcomputer, adapted for ESP-12S / ESP-12F / ESP-07 modules using active RTS/CTS hardware flow control on Port C (PC2 / PC3).

## Key Improvements
- Full Wi-Fi & Stack Overview: Displays connected SSID, RSSI signal strength (dBm), local IP, CIPMUX mode, CIPRECVMODE state, and decoded TCP/IP stack status.
- Detailed Socket Table: Lists socket ID, protocol, remote address, remote port, local port, and role/state (Client or Server).
- Local Host Resolution (/Mos/hosts): Translates remote IPs into local host aliases by default and supports -n for numeric-only output.
- Non-Destructive Flow Control (uart1_fc.asm): Reads status cleanly with UART1_IER isolation without altering existing CIPMUX/CIPMODE socket settings.

## Hardware Requirements & Wiring
Requires an **ESP-12S** (recommended) or **ESP-12F/07** running standard Espressif AT firmware (`115200 bps, 8N1`) wired to Agon's **Port C** GPIO header:

![Agon Light 2 to ESP-12S Wi-Fi Hardware Flow Control Wiring Diagram](https://github.com/Radiotux/Agon-Tools/raw/main/esp12-test/preview.jpeg)

*(For users with standard ESP-01/01S modules without RTS/CTS pins, please use the software-timed version in [Radiotux/Agon-Software](https://github.com/Radiotux/Agon-Software)).*
#
# Compilation

Build using the AgonDev toolchain from the netstat/ directory:

make clean && make

Copy the resulting binary bin/netstat.bin into your /Bin/ directory on the Agon microSD card.

## Usage

netstat       Show Wi-Fi/TCP state and active sockets with /Mos/hosts aliases
netstat -n    Show numerical IP addresses only


