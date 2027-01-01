Colección de utilidades nativas de red para computadoras **Agon** (Agon Light, Agon Light 2, Console8 y sistemas compatibles con eZ80), diseñada específicamente para aprovechar el **control de flujo por hardware (`RTS/CTS`)** a través del **Puerto C (`UART1`)** utilizando módulos Wi-Fi de la **serie ESP-12**.

> **Nota para usuarios con módulo estándar ESP-01S / Olimex:** Los módulos ESP-01/01S de fábrica no exponen los pines `RTS` y `CTS` en su conector. Si tu Agon utiliza un módulo ESP-01S estándar, utiliza el repositorio clásico con temporización por software: https://github.com/Radiotux/Agon-Software 

---

## Módulos Wi-Fi Soportados

Este repositorio es compatible con **módulos basados en ESP8266** ejecutando el **firmware AT estándar de Espressif** (`115200 bps, 8N1`) que expongan los pines `GPIO13` (`CTS`) y `GPIO15` (`RTS`):

* **ESP-12S** *(Recomendado — integra internamente las resistencias pull-up/pull-down en `EN`, `RST`, `GPIO0`, `GPIO2` y `GPIO15`)*
* **ESP-12F** *(Compatible — requiere resistencias externas pull-up en `EN`/`GPIO0`/`GPIO2` y pull-down en `GPIO15` si no va montado en placa adaptadora)*
* **ESP-12E** *(Compatible con los mismos requisitos de resistencias externas de arranque que el ESP-12F)*
* **ESP-07 / ESP-07S** *(Compatible — mismo pinout del ESP8266EX con conector para antena externa)*
* **NodeMCU / Wemos D1 Mini (basados en ESP-12)** *(Compatible exponiendo `D7`/`GPIO13` y `D8`/`GPIO15` con niveles lógicos de 3.3V)*

---

## Características Principales de Esta Versión

1. **Control de Flujo por Hardware sin Pérdida de Datos (`uart1_fc.asm`):**
   * Dado que el firmware estándar de Agon MOS no gestiona las líneas de control de módem en `UART1` mediante `mos_uopen`, estas herramientas controlan directamente el **Puerto C** a nivel de registros (`PC2` = `/RTS1`, `PC3` = `/CTS1`) mediante rutinas de bajo nivel en ensamblador eZ80 (modo ADL).
   * Durante las escrituras en la tarjeta microSD (`mos_fwrite`), `/RTS1` pasa a nivel alto (`1`), pausando de inmediato al módulo ESP por hardware y evitando cualquier desbordamiento del FIFO de 16 bytes de la UART.
2. **Eliminación de Retardos Artificiales entre Bytes:**
   * Se eliminan los bucles de espera por software entre bytes transmitidos. Los datos se envían a velocidad plena de línea (`115200 bps`), regulados exclusivamente por la señal `RTS` del módulo ESP (`PC3`).
3. **Transferencias en Bloques de 2 KB:**
   * Utiliza bloques de datos de `2048 bytes` (`AT+CIPRECVDATA` / `AT+CIPSEND`) para maximizar el rendimiento manteniendo total estabilidad.
4. **Transferencias en Lote con Comodines (`*` y `?`):**
   * Tanto `get` como `put` soportan de forma nativa los comodines `*` y `?` (sin distinción entre mayúsculas y minúsculas para compatibilidad con FAT32), descargando (`NLST`) o subiendo secuencialmente los archivos coincidentes. Se puede pulsar `ESC` en cualquier momento para cancelar el lote.
5. **Keep-Alive Automático y Manejo Limpio de Inactividad:**
   * El intérprete de comandos no bloqueante envía comandos `NOOP` periódicos durante los periodos de inactividad y detecta limpiamente si el servidor cierra la sesión por tiempo de espera.
6. **Restauración Limpia del Hardware al Salir:**
   * Al finalizar la ejecución (ya sea mediante `quit` o por desconexión del servidor), cada utilidad desactiva automáticamente el control de flujo en el módulo ESP (`AT+UART_CUR=115200,8,1,0,0`) y devuelve `PC2` y `PC3` a modo entrada de alta impedancia (`uart1_fc_deinit`), permitiendo seguir usando las utilidades de red clásicas sin necesidad de reiniciar el Agon.
7. **Compatibilidad Nativa a `115200 bps`:**
   * Opera a la velocidad estándar de fábrica de `115200 bps` en ambos extremos, alineándose con el límite físico real de escritura SPI hacia la microSD en el eZ80 y evitando problemas de desincronización de baudios.

---

## Cableado de Hardware (Puerto C del Agon ↔ ESP-12S/F)

Todas las señales operan con **niveles lógicos de 3.3V**. No conectar señales de 5V al eZ80 ni al ESP8266.

| Pin GPIO Agon | Función eZ80 | Dirección | Pin ESP-12S / ESP-12F | Función en el ESP |
| :--- | :--- | :---: | :--- | :--- |
| **`3.3V`** | Alimentación | $\rightarrow$ | **`VCC`** | Alimentación 3.3V *(usar capacitor de desacoplo de 100–470 µF)* |
| **`GND`** | Masa / Tierra | $\leftrightarrow$ | **`GND`** | Masa / Tierra |
| **`PC0`** | `TxD1` (UART1 TX) | $\rightarrow$ | **`RXD`** | UART0 RX |
| **`PC1`** | `RxD1` (UART1 RX) | $\leftarrow$ | **`TXD`** | UART0 TX |
| **`PC2`** | `/RTS1` (Salida) | $\rightarrow$ | **`GPIO13`** | `CTS` (Clear To Send, activo en bajo) |
| **`PC3`** | `/CTS1` (Entrada) | $\leftarrow$ | **`GPIO15`** | `RTS` (Request To Send, activo en bajo) |

*(Nota: Desconecta o deshabilita el módulo ESP-01S de fábrica en `UART1` para evitar conflictos eléctricos sobre la línea `PC1` / `RxD1`).*

---

## Pruebas Reales de Rendimiento e Integridad Medidas en Servidor (`vsftpd` a 115,200 bps)

Todas las velocidades indicadas a continuación fueron registradas directamente en el servidor FTP (`vsftpd`) utilizando hardware **Agon** real (`eZ80 a 18.432 MHz`) conectado a un módulo **ESP-12S** vía Wi-Fi:

### 1. Prueba de Integridad de Ida y Vuelta con Archivo Grande
* **Archivo de prueba:** `wolf3d-0.0.2a.zip` (**21.135.572 bytes** / ~20,16 MiB)
* **Descarga (`get` hacia microSD):** **8,45 KB/s** sostenidos
* **Subida (`put` desde microSD):** **5,76 KB/s** sostenidos *(mejora de +70 % frente a las transferencias reguladas por software)*
* **Integridad de ida y vuelta (`42,27 MB` movidos en total):** **100 % idéntico bit a bit** (suma `SHA-256` verificada sin diferencias entre el archivo original y el resubido, cero bytes perdidos o corruptos).

### 2. Prueba de Transferencia Múltiple con Comodines (`get *.bin` y `put *.bin`)
* **Descarga en lote (`get *.bin`, 6 archivos / ~1,0 MB total):** **8,46 – 9,34 KB/s** sostenidos en binarios medianos/grandes (`99 KB` – `382 KB`), omitiendo subdirectorios automáticamente.
* **Subida en lote (`put *.bin`, 7 archivos / ~1,04 MB total):** **4,15 – 6,05 KB/s** sostenidos en todos los archivos.

---

## Utilidades Incluidas

* **`esp12f` (Diagnóstico de Control de Flujo por Hardware):** Envía `AT+UART_CUR=115200,8,1,0,3` y `AT+GMR` aplicando un retardo intencional de 20 ms por cada byte recibido para comprobar que `/RTS1` y `/CTS1` están correctamente cableados y frenan al módulo ESP sin pérdida en el FIFO.
* **`ftp` (Cliente FTP Binario Pasivo):** Cliente FTP completo con soporte para `ls`, `lls`, `cd`, `lcd`, `pwd`, `get <archivo|patrón>`, `put <archivo|patrón>` y `quit` mediante bloques de 2 KB regulados por hardware.

---

## Compilación desde el Código Fuente

Compilado con **AgonDev** (Clang + GNU Binutils para eZ80 en modo ADL):

```bash
make
```
