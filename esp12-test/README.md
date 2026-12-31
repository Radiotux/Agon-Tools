### Hardware Wiring (Agon Port C <-> ESP-12S/F)
Because standard Agon MOS does not manage UART1 hardware flow control, these utilities control `PC2` and `PC3` directly at register level:

* **Agon `3.3V`** -> ESP-12S `VCC` (use a solid 3.3V rail with a 100–470 µF decoupling capacitor)
* **Agon `GND`** -> ESP-12S `GND`
* **Agon `PC0` (`TxD1`)** -> ESP-12S `RXD`
* **Agon `PC1` (`RxD1`)** -> ESP-12S `TXD`
* **Agon `PC2` (`/RTS1`)** -> ESP-12S `GPIO13` (`CTS`)
* **Agon `PC3` (`/CTS1`)** -> ESP-12S `GPIO15` (`RTS`)

Run `*esp12f` to verify your wiring: the test enforces a 20 ms delay per received byte while printing `AT+GMR`. If flow control is working properly, the entire response (~128 bytes) will print slowly without dropping a single character.
