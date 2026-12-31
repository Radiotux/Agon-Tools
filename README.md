# Network Utilities for Agon — ESP-12 Series Edition (Active Hardware Flow Control)

A collection of native network utilities for **Agon** microcomputers (**Agon Light**, **Agon Light 2**, **Console8**, and eZ80-compatible systems), specifically engineered to take full advantage of **active hardware flow control (`RTS/CTS`)** over **Port C (`UART1`)** using **ESP-12 series** Wi-Fi modules.

> **Important Note for Standard ESP-01 / ESP-01S / Olimex Users:**  
> Factory **ESP-01 / ESP-01S** modules do not expose the `RTS` and `CTS` pins on their header. If your Agon uses a standard ESP-01/S module (without hardware flow control), please use the classic software-timed network utilities available in the main repository:  
> 👉 **[https://github.com/Radiotux/Agon-Software](https://github.com/Radiotux/Agon-Software)**

---

## 📡 Supported Wi-Fi Modules

All utilities in this repository require an **ESP8266-based module** running standard **Espressif AT firmware** (`115200 bps, 8N1`) that exposes the **`GPIO13` (`CTS`)** and **`GPIO15` (`RTS`)** pins:

* **ESP-12S** *(Recommended — integrates internal pull-up/pull-down resistors on `EN`, `RST`, `GPIO0`, `GPIO2`, and `GPIO15`)*
* **ESP-12F** *(Supported — requires external pull-up resistors on `EN`/`GPIO0`/`GPIO2` and a pull-down resistor on `GPIO15` if not mounted on an adapter board)*
* **ESP-12E** *(Supported — requires the same external boot resistors as the ESP-12F)*
* **ESP-07 / ESP-07S** *(Supported — identical ESP8266EX pinout with an external U.FL antenna connector)*
* **NodeMCU / Wemos D1 Mini (ESP-12 based)** *(Supported when exposing `D7`/`GPIO13` and `D8`/`GPIO15` at 3.3V logic levels)*

---

## ⚡ Key Features

* **Lossless Hardware Flow Control (`uart1_fc.asm`):** Low-level eZ80 assembly routines (ADL mode) directly drive Port C registers (`PC2` = `/RTS1`, `PC3` = `/CTS1`), pausing the ESP module during microSD card writes (`mos_fwrite`) to prevent UART FIFO overflows.
* **Zero Artificial Inter-Byte Delays:** Data is transmitted at full line speed (`115200 bps`), governed strictly by the ESP module's `RTS` signal (`PC3`).
* **2 KB Block Transfers:** Uses `2048-byte` passive TCP chunks (`AT+CIPRECVMODE=1`) for high throughput and verified bit-for-bit integrity (`SHA-256` tested).
* **Clean Hardware Restoration on Exit:** Automatically resets the ESP UART configuration (`AT+UART_CUR=115200,8,1,0,0`) and returns `PC2`/`PC3` to high-impedance input mode upon exit so classic utilities remain usable without rebooting.

---

## 🔌 Hardware Wiring (Agon Port C ↔ ESP-12S/F)

All signals operate at **3.3V logic levels**. Do not connect 5V signals to the eZ80 or the ESP8266.

| Agon GPIO Pin | eZ80 Function | Direction | ESP-12S / ESP-12F Pin | ESP Function |
| :--- | :--- | :---: | :--- | :--- |
| **`3.3V`** | Power | $\rightarrow$ | **`VCC`** | 3.3V Supply *(use a 100–470 µF decoupling capacitor)* |
| **`GND`** | Ground | $\leftrightarrow$ | **`GND`** | Ground |
| **`PC0`** | `TxD1` (UART1 TX) | $\rightarrow$ | **`RXD`** | UART0 RX |
| **`PC1`** | `RxD1` (UART1 RX) | $\leftarrow$ | **`TXD`** | UART0 TX |
| **`PC2`** | `/RTS1` (Output) | $\rightarrow$ | **`GPIO13`** | `CTS` (Clear To Send, active low) |
| **`PC3`** | `/CTS1` (Input) | $\leftarrow$ | **`GPIO15`** | `RTS` (Request To Send, active low) |

*(Note: Disconnect or disable the stock ESP-01S module on `UART1` to avoid electrical contention on `PC1` / `RxD1`.)*

---

## 📂 Included Utilities

* **`esp12-test`:** Hardware flow control diagnostic tool (`AT+UART_CUR=115200,8,1,0,3` + `AT+GMR` with intentional 20 ms per-byte read delays to verify `/RTS1` and `/CTS1` signaling).
* **`ftp`:** Passive binary FTP client with wildcard batch transfers (`get` / `put` with `*` and `?`), non-blocking `ESC` abort, and automatic `NOOP` keep-alive.
* **`wifi`:** A native interactive Wi-Fi configuration utility for **Agon** computers (Agon Light, Agon Light 2, Console8, and eZ80-compatible builds), engineered to take advantage of **RTS/CTS hardware flow control** over **Port C (`UART1`)** on **ESP-12 series** Wi-Fi modules.

---

## 🛠 Compilation

All programs in this repository are built using ** [AgonDev]([https://github.com/AgonCommunity/agondev](https://github.com/AgonCommunity/agondev))** (Clang + GNU Binutils for eZ80 in ADL mode):

1. Navigate to the desired utility's directory (e.g., `cd program/src`).
2. Run `make` to build the binary.

---

## 🔗 Official & Community Resources

* **Classic Agon Utilities (ESP-01/S & System Tools):** [Radiotux/Agon-Software](https://github.com/Radiotux/Agon-Software)
* **Toolchain:** [AgonDev (C/C++ Toolchain)](https://github.com/AgonCommunity/agondev)
* **Emulator:** [Fab Agon Emulator](https://github.com/AgonCommunity/fab-agon-emulator)
* **Documentation (English):** [Agon Community Documentation]( https://github.com/AgonCommunity/agon-docs)
* **Documentación (Español):** [Agon Documentación en Español](https://radiotux.github.io/Agon-Docs-ES/)

---

## 📄 License

This project is released as **Free Software**. You are free to use, study, modify, and redistribute the source code under the terms of open-source development.
