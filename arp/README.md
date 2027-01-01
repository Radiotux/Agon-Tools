
## arp (ESP-12S/F Hardware Flow Control & Subnet Scanner Edition)

Native ARP cache display and active local subnet discovery utility for the Agon Light / Agon Light 2 microcomputer, specifically adapted for ESP-12S / ESP-12F / ESP-07 Wi-Fi modules using active RTS/CTS hardware flow control on Port C (PC2 / PC3).

## Key Improvements

• Hardware Flow Control (uart1_fc.asm): Drives eZ80 Port C lines (PC2 = /RTS1, PC3 = /CTS1) directly while isolating UART1 interrupts (UART1_IER) so serial buffers never overflow during rapid sweeps.
• Active LAN Neighbor Discovery: Combines fast ICMP echo probes (AT+PING) with short TCP connection checks (CONNECT on common LAN ports) to detect local devices even when ICMP is blocked.
• Reverse Hostname Resolution (/Mos/hosts): Matches discovered IPs against local aliases in /Mos/hosts, ignoring comments and supporting multiple host entries.
• Clean Hardware Exit: Resets the ESP-12S to standard AT settings (ATE1, AT+UART_CUR=115200,8,1,0,0) and releases Port C pins when finished or aborted with ESC.

## Hardware Requirements & Wiring

Requires an **ESP-12S** (recommended) or **ESP-12F/07** running standard Espressif AT firmware (`115200 bps, 8N1`) wired to Agon's **Port C** GPIO header:

![Agon Light 2 to ESP-12S Wi-Fi Hardware Flow Control Wiring Diagram](https://github.com/Radiotux/Agon-Tools/raw/main/esp12-test/preview.jpeg)

*(For users with standard ESP-01/01S modules without RTS/CTS pins, please use the software-timed version in [Radiotux/Agon-Software](https://github.com/Radiotux/Agon-Software)).*

## Compilation

Build using the AgonDev toolchain from the ping/ directory:
make clean && make
Copy the resulting binary bin/ping.bin into your /Bin/ directory on the Agon microSD card.

## Usage

arp <start_ip> <end_ip>

## Examples

*arp -s 
