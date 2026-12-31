# Agon Wi-Fi Manager (`wifi`) — ESP-12 Series Edition

A native interactive Wi-Fi configuration utility for **Agon** computers (Agon Light, Agon Light 2, Console8, and eZ80-compatible builds), engineered to take advantage of **RTS/CTS hardware flow control** over **Port C (`UART1`)** on **ESP-12 series** Wi-Fi modules.

> **Note for standard ESP-01S / Olimex module users:** Standard ESP-01/01S modules do not expose the `RTS` and `CTS` pins on their header. This utility requires `PC2` (`/RTS1`) and `PC3` (`/CTS1`) wired to `GPIO13` (`CTS`) and `GPIO15` (`RTS`).

---

## Supported Wi-Fi Modules

Compatible with **ESP8266-based modules** running standard **Espressif AT Firmware** (`115200 bps, 8N1`) that expose `GPIO13` (`CTS`) and `GPIO15` (`RTS`):

* **ESP-12S** *(Recommended — integrates internal pull-up/pull-down resistors on `EN`, `RST`, `GPIO0`, `GPIO2`, and `GPIO15`)*
* **ESP-12F / ESP-12E** *(Compatible — requires external boot resistors if not mounted on an adapter board)*
* **ESP-07 / ESP-07S** *(Compatible — same ESP8266EX pinout with external antenna connector)*
* **NodeMCU / Wemos D1 Mini (ESP-12 based)** *(Compatible when exposing `D7`/`GPIO13` and `D8`/`GPIO15` at 3.3V logic)*

---

## Key Features

1. **Lossless Multi-AP Scanning (`AT+CWLAPOPT=1,15` + `AT+CWLAP`):**
   * Uses `8 KB` receive buffering governed by hardware `/RTS` and `/CTS` (`uart1_fc.asm`), preventing FIFO overflows even in dense Wi-Fi environments with 20+ nearby access points.
   * Automatically sorts detected networks by signal strength (`RSSI`) and displays index number, `SSID`, security mode (`OPEN`, `WEP`, `WPA_PSK`, `WPA2_PSK`, `WPA_WPA2`), signal (`dBm`), and channel.
   * Press `ESC` at any time to abort an ongoing scan.
2. **Easy Index Selection & Hidden SSID Support:**
   * Select a network simply by typing its list number (`1`–`24`), or choose `0` to manually enter a hidden `SSID`.
3. **Interactive Error Recovery:**
   * If a connection attempt fails (e.g., wrong password, timeout, or unreachable AP), `wifi` displays the exact error reason and lets you choose between:
     * **`[R]` Retry password** for the same `SSID` without re-scanning
     * **`[C]` Choose another network** / rescan
     * **`[Q]` Quit**
4. **Special Character Escaping & Persistent Flash Storage:**
   * Automatically escapes quotes (`"`), backslashes (`\`), and commas (`,`) in `SSID` names and passwords before issuing `AT+CWJAP`.
   * Saves valid credentials directly into the ESP-12 module's non-volatile Flash memory so the Agon reconnects automatically on future power-ups.
5. **Full Compatibility with Legacy Tools (`ping`, `ntpsync`, `ifconfig`, `route`):**
   * Upon exiting (whether after connecting or quitting), `wifi` restores factory AT defaults (`ATE1` echo ON and `AT+UART_CUR=115200,8,1,0,0`), flushes `UART1`, and returns `PC2` and `PC3` to high-impedance inputs (`uart1_fc_deinit`). Standard networking utilities work immediately without rebooting or power-cycling the Agon.

---

## Hardware Wiring (Agon Port C <-> ESP-12S/F)

All signals operate at **3.3V logic**. Do not connect 5V signals to the eZ80 or ESP8266.

| Agon GPIO Pin | eZ80 Function | Direction | ESP-12S / ESP-12F Pin | ESP Function |
| :--- | :--- | :---: | :--- | :--- |
| **`3.3V`** | Power | → | **`VCC`** | 3.3V Power *(add 100–470 µF decoupling cap)* |
| **`GND`** | Ground | \(\leftrightarrow\) | **`GND`** | Ground |
| **`PC0`** | `TxD1` (UART1 TX) | → | **`RXD`** | UART0 RX |
| **`PC1`** | `RxD1` (UART1 RX) | ← | **`TXD`** | UART0 TX |
| **`PC2`** | `/RTS1` (Output) | → | **`GPIO13`** | `CTS` (Clear To Send, active low) |
| **`PC3`** | `/CTS1` (Input) | ← | **`GPIO15`** | `RTS` (Request To Send, active low) |

---

## Usage

Run from the MOS command prompt:

```text
*wifi
```

1. Wait for the automatic scan to list nearby Wi-Fi networks sorted by signal strength.
2. Enter the **network number** (or `0` for a hidden network, `R` to rescan, `Q` to quit).
3. Enter the **Wi-Fi password** when prompted.
4. Once connected, `wifi` displays the assigned DHCP IP address, restores standard UART1 settings, and returns cleanly to MOS.

---

## Building from Source

Built with **AgonDev** (Clang + GNU Binutils for eZ80 in ADL mode):

```bash
make
```
