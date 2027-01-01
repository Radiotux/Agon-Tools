# route (ESP-12S/F Hardware Flow Control Edition)

Unix-style IP routing table utility for the Agon Light / Agon Light 2 microcomputer, adapted for ESP-12S / ESP-12F / ESP-07 modules using active RTS/CTS hardware flow control on Port C (PC2 / PC3).

## Key Improvements
- Hardware Flow Control (uart1_fc.asm): Drives eZ80 Port C lines (PC2 = /RTS1, PC3 = /CTS1) with UART1_IER isolation.
- Bitwise Subnet Calculation: Computes exact network addresses via IP & Netmask instead of assuming Class C layouts.
- Local Host Resolution (/Mos/hosts): Displays gateway aliases by default and supports -n for numeric-only output.
- Gateway Reachability Check (-c): Performs a fast ICMP probe to verify if the Default Gateway is up and measures RTT.

## Hardware Requirements & Wiring

Requires an **ESP-12S** (recommended) or **ESP-12F/07** running standard Espressif AT firmware (`115200 bps, 8N1`) wired to Agon's **Port C** GPIO header:

![Agon Light 2 to ESP-12S Wi-Fi Hardware Flow Control Wiring Diagram](https://github.com/Radiotux/Agon-Tools/raw/main/esp12-test/preview.jpeg)

*(For users with standard ESP-01/01S modules without RTS/CTS pins, please use the software-timed version in [Radiotux/Agon-Software](https://github.com/Radiotux/Agon-Software)).*

## Compilation

Build using the AgonDev toolchain from the route/ directory:

make clean && make

Copy the resulting binary bin/route.bin into your /Bin/ directory on the Agon microSD card.

## Usage

route        Show IP routing table with /Mos/hosts gateway aliases
route -n     Show numerical IP addresses only
route -c     Verify Default Gateway reachability via ICMP


