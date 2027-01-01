
A dedicated collection of native networking utilities for **Agon** computers (Agon Light, Agon Light 2, Console8, and eZ80-compatible builds), specifically engineered to leverage **RTS/CTS hardware flow control** over **Port C (`UART1`)** using **ESP-12 series** Wi-Fi modules.

> **Note for standard ESP-01S / Olimex module users:** Standard ESP-01/01S modules do not expose the `RTS` and `CTS` pins on their header. If your Agon uses a stock ESP-01S module, please use the standard software-throttled repository instead https://github.com/Radiotux/Agon-Software

---

## Supported Wi-Fi Modules

This repository supports **ESP8266-based modules** running standard **Espressif AT Firmware** (`115200 bps, 8N1`) that expose `GPIO13` (`CTS`) and `GPIO15` (`RTS`):

* **ESP-12S** *(Recommended — includes internal pull-up/pull-down resistors on `EN`, `RST`, `GPIO0`, `GPIO2`, and `GPIO15`)*
* **ESP-12F** *(Compatible — requires external pull-up resistors on `EN`/`GPIO0`/`GPIO2` and pull-down on `GPIO15` if not mounted on an adapter board)*
* **ESP-12E** *(Compatible with the same external boot resistor requirements as ESP-12F)*
* **ESP-07 / ESP-07S** *(Compatible — same ESP8266EX pinout with external antenna connector)*
* **NodeMCU / Wemos D1 Mini (ESP-12 based)** *(Compatible when exposing `D7`/`GPIO13` and `D8`/`GPIO15` at 3.3V logic)*

---

## Key Features of This Version

1. **Zero-Drop Hardware Flow Control (`uart1_fc.asm`):**
   * Because standard Agon MOS does not manage `UART1` modem control lines via `mos_uopen`, these tools control **Port C** directly at register level (`PC2` = `/RTS1`, `PC3` = `/CTS1`) via low-level eZ80 ADL assembly routines.
   * During microSD card writes (`mos_fwrite`), `/RTS1` is asserted high (`1`), immediately pausing the ESP module at the hardware level and preventing 16-byte UART FIFO overflows.
2. **Elimination of Artificial Inter-Byte Delays:**
   * Removes software busy-wait loops between transmitted bytes. Data is pushed at full `115200 bps` wire speed, governed strictly by the ESP module's `RTS` signal (`PC3`).
3. **2 KB Burst Transfers:**
   * Uses `2048-byte` data chunks (`AT+CIPRECVDATA` / `AT+CIPSEND`) to maximize throughput without sacrificing reliability.
4. **Wildcard Batch Transfers (`*` and `?`):**
   * Both `get` and `put` natively support `*` and `?` wildcards (case-insensitive for FAT32 compatibility), automatically downloading (`NLST`) or uploading matching files sequentially. Press `ESC` at any time to abort a batch operation.
5. **Automatic Keep-Alive & Clean Timeout Handling:**
   * Non-blocking command prompt sends periodic `NOOP` keep-alive commands during idle periods and cleanly detects remote server timeouts/disconnects.
6. **Clean Hardware Restoration on Exit:**
   * Upon closing (whether via `quit` or remote timeout), every utility automatically disables flow control on the ESP module (`AT+UART_CUR=115200,8,1,0,0`) and restores `PC2` and `PC3` to high-impedance inputs (`uart1_fc_deinit`), ensuring legacy Agon network tools continue working without rebooting the system.
7. **Native `115200 bps` Compatibility:**
   * Operates at the factory default `115200 bps` on both ends, matching the real-world SPI microSD write ceiling on the eZ80 while avoiding baud-rate desynchronization issues.

---

## Hardware Wiring (Agon Port C <-> ESP-12S/F)

All signals operate at **3.3V logic**. Do not connect 5V signals to the eZ80 or ESP8266.

| Agon GPIO Pin | eZ80 Function | Direction | ESP-12S / ESP-12F Pin | ESP Function |
| :--- | :--- | :---: | :--- | :--- |
| **`3.3V`** | Power | $\rightarrow$ | **`VCC`** | 3.3V Power *(add 100–470 µF decoupling cap)* |
| **`GND`** | Ground | $\leftrightarrow$ | **`GND`** | Ground |
| **`PC0`** | `TxD1` (UART1 TX) | $\rightarrow$ | **`RXD`** | UART0 RX |
| **`PC1`** | `RxD1` (UART1 RX) | $\leftarrow$ | **`TXD`** | UART0 TX |
| **`PC2`** | `/RTS1` (Output) | $\rightarrow$ | **`GPIO13`** | `CTS` (Clear To Send, active low) |
| **`PC3`** | `/CTS1` (Input) | $\leftarrow$ | **`GPIO15`** | `RTS` (Request To Send, active low) |

*(Note: Disconnect or disable any stock ESP-01S module connected to `UART1` to avoid bus contention on `PC1` / `RxD1`).*

---

## Verified Server-Side Benchmarks & Integrity (`vsftpd` at 115,200 bps)

All throughput figures below were measured directly on the host FTP server (`vsftpd`) using physical **Agon** hardware (`18.432 MHz eZ80`) connected to an **ESP-12S** over Wi-Fi:

### 1. Large Single-File Round-Trip Integrity Test
* **Payload:** `wolf3d-0.0.2a.zip` (**21,135,572 bytes** / ~20.16 MiB)
* **Download (`get` to microSD):** **8.45 KB/s** sustained
* **Upload (`put` from microSD):** **5.76 KB/s** sustained *(+70% improvement over software-paced transfers)*
* **Round-Trip Data Integrity (`42.27 MB` total moved):** **100% bit-exact** (`SHA-256` checksum verified identical between original and re-uploaded files, zero dropped or corrupted bytes).

### 2. Multi-File Wildcard Batch Test (`get *.bin` & `put *.bin`)
* **Batch Download (`get *.bin`, 6 files / ~1.0 MB total):** **8.46 – 9.34 KB/s** sustained on medium/large binaries (`99 KB` – `382 KB`), skipping subdirectories automatically.
* **Batch Upload (`put *.bin`, 7 files / ~1.04 MB total):** **4.15 – 6.05 KB/s** sustained across all files.

---

## Included Utilities

* **`esp12f` (Hardware Flow Control Diagnostic):** Sends `AT+UART_CUR=115200,8,1,0,3` and `AT+GMR` while enforcing a 20 ms delay per received byte to verify that `/RTS1` and `/CTS1` are properly wired and throttling the ESP module without FIFO loss.
* **`ftp` (Passive Binary FTP Client):** Full-featured FTP client supporting `ls`, `lls`, `cd`, `lcd`, `pwd`, `get <file|pattern>`, `put <file|pattern>`, and `quit` with 2 KB hardware-throttled block transfers.

---

## Building from Source

Built with **AgonDev** (Clang + GNU Binutils for eZ80 in ADL mode):

```bash
make
```
