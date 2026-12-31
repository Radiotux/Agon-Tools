# Gestor Wi-Fi para Agon (`wifi`) — Edición Serie ESP-12

Utilidad nativa e interactiva de configuración Wi-Fi para computadoras **Agon** (Agon Light, Agon Light 2, Console8 y sistemas compatibles con eZ80), diseñada para aprovechar el **control de flujo por hardware (`RTS/CTS`)** a través del **Puerto C (`UART1`)** en módulos Wi-Fi de la **serie ESP-12**.

> **Nota para usuarios con módulo estándar ESP-01S / Olimex:** Los módulos ESP-01/01S de fábrica no exponen los pines `RTS` y `CTS` en su conector. Esta utilidad requiere tener cableados `PC2` (`/RTS1`) y `PC3` (`/CTS1`) hacia `GPIO13` (`CTS`) y `GPIO15` (`RTS`).

---

## Módulos Wi-Fi Soportados

Compatible con **módulos basados en ESP8266** ejecutando el **firmware AT estándar de Espressif** (`115200 bps, 8N1`) que expongan `GPIO13` (`CTS`) y `GPIO15` (`RTS`):

* **ESP-12S** *(Recomendado — integra internamente las resistencias pull-up/pull-down en `EN`, `RST`, `GPIO0`, `GPIO2` y `GPIO15`)*
* **ESP-12F / ESP-12E** *(Compatible — requiere resistencias externas de arranque si no va montado en placa adaptadora)*
* **ESP-07 / ESP-07S** *(Compatible — mismo pinout del ESP8266EX con conector para antena externa)*
* **NodeMCU / Wemos D1 Mini (basados en ESP-12)** *(Compatible exponiendo `D7`/`GPIO13` y `D8`/`GPIO15` con niveles lógicos de 3.3V)*

---

## Características Principales

1. **Escaneo de Redes sin Pérdida de Datos (`AT+CWLAPOPT=1,15` + `AT+CWLAP`):**
   * Utiliza un búfer de recepción de `8 KB` gobernado por `/RTS` y `/CTS` por hardware (`uart1_fc.asm`), evitando desbordamientos del FIFO incluso en entornos saturados con más de 20 puntos de acceso cercanos.
   * Ordena automáticamente las redes detectadas por intensidad de señal (`RSSI`) y muestra número de índice, `SSID`, tipo de seguridad (`OPEN`, `WEP`, `WPA_PSK`, `WPA2_PSK`, `WPA_WPA2`), señal (`dBm`) y canal.
   * Permite cancelar el barrido en cualquier momento pulsando `ESC`.
2. **Selección por Número y Soporte para Redes Ocultas:**
   * Basta con escribir el número de la red deseada (`1`–`24`), o elegir `0` para introducir manualmente el `SSID` de una red oculta.
3. **Recuperación Interactiva ante Errores:**
   * Si falla la conexión (contraseña incorrecta, tiempo de espera agotado o punto de acceso inaccesible), `wifi` indica el motivo exacto del error y permite elegir entre:
     * **`[R]` Reintentar contraseña** para el mismo `SSID` sin volver a escanear
     * **`[C]` Elegir otra red** / volver a escanear
     * **`[Q]` Salir**
4. **Escape Automático de Caracteres Especiales y Guardado en Flash:**
   * Escapa automáticamente comillas (`"`), barras invertidas (`\`) y comas (`,`) en nombres `SSID` y contraseñas antes de ejecutar `AT+CWJAP`.
   * Guarda las credenciales válidas en la memoria Flash no volátil del módulo ESP-12 para que el Agon se reconecte automáticamente en futuros encendidos.
5. **Compatibilidad Total con Utilidades Clásicas (`ping`, `ntpsync`, `ifconfig`, `route`):**
   * Al salir (tanto tras conectarse como al cancelar), `wifi` restaura los valores AT de fábrica (`ATE1` eco activo y `AT+UART_CUR=115200,8,1,0,0`), vacía el FIFO de `UART1` y devuelve `PC2` y `PC3` a modo entrada de alta impedancia (`uart1_fc_deinit`). Todas las utilidades de red clásicas funcionan de inmediato sin reiniciar ni apagar el Agon.

---

## Cableado de Hardware (Puerto C del Agon ↔ ESP-12S/F)

Todas las señales operan con **niveles lógicos de 3.3V**. No conectar señales de 5V al eZ80 ni al ESP8266.

| Pin GPIO Agon | Función eZ80 | Dirección | Pin ESP-12S / ESP-12F | Función en el ESP |
| :--- | :--- | :---: | :--- | :--- |
| **`3.3V`** | Alimentación | → | **`VCC`** | Alimentación 3.3V *(usar capacitor de desacoplo de 100–470 µF)* |
| **`GND`** | Masa / Tierra | \(\leftrightarrow\) | **`GND`** | Masa / Tierra |
| **`PC0`** | `TxD1` (UART1 TX) | → | **`RXD`** | UART0 RX |
| **`PC1`** | `RxD1` (UART1 RX) | ← | **`TXD`** | UART0 TX |
| **`PC2`** | `/RTS1` (Salida) | → | **`GPIO13`** | `CTS` (Clear To Send, activo en bajo) |
| **`PC3`** | `/CTS1` (Entrada) | ← | **`GPIO15`** | `RTS` (Request To Send, activo en bajo) |

---

## Uso

Ejecutar desde la línea de comandos de MOS:

```text
*wifi
```

1. Espera a que finalice el escaneo automático ordenado por intensidad de señal.
2. Introduce el **número de red** (o `0` para red oculta, `R` para volver a escanear, `Q` para salir).
3. Escribe la **contraseña Wi-Fi** cuando se solicite.
4. Una vez conectado, `wifi` muestra la dirección IP asignada por DHCP, restaura la configuración estándar de UART1 y regresa limpiamente a MOS.

---

## Compilación desde el Código Fuente

Compilado con **AgonDev** (Clang + GNU Binutils para eZ80 en modo ADL):

```bash
make
```
