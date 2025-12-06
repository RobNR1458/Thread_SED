# Thread SED (Sleepy End Device) - Documentación del Sistema

## Descripción General

**Thread SED** es un cliente Thread optimizado para operación de bajo consumo (Sleepy End Device) basado en ESP32-C6 que integra el sensor ambiental BME680 de Bosch. Este sistema implementa un nodo de red mesh Thread que recopila datos ambientales (temperatura, humedad, presión atmosférica y calidad del aire) y los transmite al Thread Border Router mediante protocolo CoAP.

El proyecto está diseñado para aplicaciones IoT alimentadas por batería, logrando una vida útil de hasta 20 meses con batería LiPo de 2000 mAh gracias a la implementación de Sleepy End Device mode, gestión inteligente de energía y sincronización de lecturas de sensor con el polling period de Thread.

### Arquitectura del Sistema

El sistema consta de 4 componentes principales que trabajan de forma coordinada:

1. **Thread Client (OpenThread Stack)**: Implementa el protocolo Thread como Minimal Thread Device (MTD) en modo SED, gestionando la conectividad mesh y el ciclo de sueño/despertar optimizado para batería.

2. **Sensor Task**: Lee periódicamente datos del BME680 vía I2C, aplica calibración de temperatura y compensación de humedad, y encola los datos para transmisión.

3. **CoAP Client**: Transmite los datos del sensor al Border Router mediante mensajes CoAP confirmables, garantizando la entrega con reintentos automáticos.

4. **Power Management**: Gestiona dinámicamente la frecuencia de CPU y los estados de sueño (light sleep) para minimizar el consumo energético sin comprometer la funcionalidad.

---

## 1. Thread Client (OpenThread Stack)

El componente Thread Client implementa la pila OpenThread configurada como Sleepy End Device (SED) para minimizar el consumo de energía mientras mantiene la conectividad con la red mesh Thread.

**Configuración Principal:**
- **Tipo de dispositivo**: MTD (Minimal Thread Device) en modo SED
- **Poll period**: 30 segundos (sincronizado con lectura de sensor)
- **Auto-start**: Habilitado (requiere dataset pre-configurado en NVS)
- **CoAP**: Habilitado con soporte para CoAP Block
- **DNS64**: Habilitado para resolución de direcciones IPv4

**Características:**
- Persistencia de credenciales de red en NVS (sobrevive a reinicios)
- Descubrimiento automático de Border Router (mesh-local EID del líder)
- Soporte para commissioning mediante dataset (formato hex)
- CLI interactivo para configuración y diagnóstico
- Gestión automática de estados de red (Detached → Child)

**Flujo de operación:**
1. **Inicialización**: Configura plataforma ESP32-C6 con radio IEEE 802.15.4 nativo
2. **Network setup**: Carga dataset desde NVS o espera configuración manual
3. **Thread start**: Inicia protocolo Thread y busca red disponible
4. **Role establishment**: Se une como Child a Router/Leader más cercano
5. **Periodic polling**: Despierta cada 30s para sincronizar datos y verificar mensajes pendientes
6. **Sleep cycle**: Entre polls, entra en light sleep para ahorrar energía

**Archivos:**
- `main/esp_ot_cli.c` - Entry point, inicialización de OpenThread y creación de tareas
- `main/esp_ot_config.h` - Configuración de plataforma (UART, radio, NVS)
- `sdkconfig.defaults` - Configuración de OpenThread (líneas 20-28, 46-48, 71-76)

---

## 2. Sensor Task - BME680

El Sensor Task gestiona la lectura periódica del BME680, un sensor ambiental 4-en-1 de Bosch que mide temperatura, humedad, presión atmosférica y resistencia de gas (indicador de calidad del aire/VOC).

**Configuración Principal:**
- **Interfaz I2C**: GPIO 22 (SDA) y GPIO 23 (SCL) - pines seguros con Thread light sleep
- **Dirección I2C**: 0x77 (configurable a 0x76 según hardware)
- **Intervalo de lectura**: 30 segundos (optimizado para batería)
- **Modo de operación**: Forced mode (sensor se duerme entre mediciones)

**Características:**
- Generación automática de Device ID desde MAC address (formato: `sensor_XXXXXX`)
- Calibración de temperatura con offset configurable (5.0°C por defecto)
- Compensación automática de humedad mediante ecuación Magnus-Tetens
- Retry logic para inicialización del sensor (3 intentos con delay de 1s)
- Delay de 5 segundos al inicio para evitar conflictos con Thread radio

**Configuración del sensor BME680:**
- **Temperatura**: Oversampling 2x, IIR filter size 3
- **Presión**: Oversampling 4x 
- **Humedad**: Oversampling 1x 
- **Gas heater**: 320°C por 150ms en perfil 0 (medición VOC)

**Flujo de datos:**
1. **Inicialización**: Espera 5s → configura I2C → inicializa BME680 con retries
2. **ID generation**: Lee MAC address → genera `device_id` único → guarda en estructura
3. **Measurement loop**: Cada 30s → activa forced mode → espera medición completa
4. **Calibration**: Aplica offset temperatura → compensa humedad automáticamente
5. **Queue**: Encola `sensor_data_t` (52 bytes) en `g_sensor_queue` para CoAP client

**Archivos:**
- `main/sensor_task.c` - Implementación de lectura y calibración
- `main/sensor_task.h` - Declaración de la tarea del sensor
- `main/sensor_calibration.h` - Constantes de calibración (offset temperatura/humedad)
- `main/sensor_data.h` - Definición de estructura `sensor_data_t` y queue

---

## 3. CoAP Client

El CoAP Client transmite los datos del sensor al Thread Border Router utilizando el protocolo CoAP (Constrained Application Protocol) sobre UDP/IPv6, garantizando entrega confiable mediante mensajes confirmables (CON).

**Configuración Principal:**
- **URI Path**: `/sensordata` 
- **Puerto**: 5683 (puerto estándar CoAP)
- **Tipo de mensaje**: CON (Confirmable) con reintentos automáticos
- **Content-Format**: 42 (application/octet-stream) para payload binario

**Características:**
- Espera automática hasta que Thread network esté operacional (role ≥ CHILD)
- Descubrimiento de Border Router mediante mesh-local EID del líder Thread
- Transmisión de estructura `sensor_data_t` completa (52 bytes)
- Callback de respuesta para ACK/NACK con logging de estadísticas
- Contador de mensajes enviados, confirmados y fallidos

**Flujo de operación:**
1. **Network wait**: Espera a que `otThreadGetDeviceRole()` retorne CHILD o superior
2. **CoAP init**: Inicializa stack CoAP con `otCoapStart()`
3. **BR discovery**: Obtiene IPv6 del Border Router (líder de la red mesh)
4. **Queue blocking**: Espera datos de `g_sensor_queue` (bloqueo infinito)
5. **Message construction**: Crea CoAP POST con payload binario `sensor_data_t`
6. **Transmission**: Envía mensaje CON al BR → espera ACK → log resultado

**Archivos:**
- `main/coap_client.c` - Implementación completa del cliente CoAP
- `main/coap_client.h` - Declaración de la tarea CoAP

---

## 4. Power Management

El sistema de Power Management optimiza el consumo energético del ESP32-C6 mediante configuración de frecuencia de CPU y aprovechamiento del modo light sleep automático de FreeRTOS.

**Configuración Principal:**
- **CPU frequency**: 80 MHz fija (no hay dynamic frequency scaling)
- **Power management**: Habilitado pero sin auto-init DFS
- **Light sleep**: Automático cuando todas las tareas están bloqueadas
- **Tickless idle**: Habilitado con 3 ticks de tiempo mínimo antes de sleep

**Características:**
- Compatible con I2C en GPIO 22/23 (fuera del dominio Low-Power)
- Thread light sleep coordinado con sensor task (ciclos de 30s)
- Configuración manual de PM para evitar conflictos con flash controller
- Sin escalado dinámico de frecuencia (evita problemas de estabilidad)

**Estados de operación:**
- **Active (sensor reading)**: ~30-40 mA durante 150ms (sensor + I2C)
- **Active (gas heater)**: ~150 mA durante 150ms (BME680 heater)
- **Active (Thread poll)**: ~50 mA durante 200ms (sincronización de red)
- **Active (CoAP TX)**: ~50-60 mA durante 100ms (transmisión UDP)
- **Light sleep**: ~2-3 mA durante 29.5s (mayor parte del ciclo de 30s)

**Restricciones importantes:**
- ⚠️ **I2C GPIO**: Debe usar GPIO 10-23 (evitar GPIO 0-7 del dominio LP)
- ⚠️ **CPU frequency**: 80 MHz es mínimo seguro para flash y radio IEEE 802.15.4
- ⚠️ **Task watchdog**: Deshabilitado durante init para permitir calibración PHY

**Archivos:**
- `main/power_config.c` - Configuración de PM (80 MHz sin DFS)
- `main/power_config.h` - Header de configuración de energía
- `sdkconfig.defaults` - Configuración global (líneas 50-86)

---

## Configuración del Proyecto

### Variables Críticas en `sdkconfig.defaults`

```ini
# OpenThread - Sleepy End Device Configuration
CONFIG_OPENTHREAD_ENABLED=y
CONFIG_OPENTHREAD_MTD=y                    # Minimal Thread Device
CONFIG_OPENTHREAD_DEVICE_TYPE_SED=y        # Sleepy End Device mode
CONFIG_OPENTHREAD_POLL_PERIOD=30000        # 30s poll (DEBE coincidir con sensor)
CONFIG_OPENTHREAD_AUTO_START=y             # Auto-start con dataset guardado
CONFIG_OPENTHREAD_COAP=y                   # Habilitar CoAP
CONFIG_OPENTHREAD_COAP_BLOCK=y             # Soporte CoAP Block
CONFIG_OPENTHREAD_DNS64_CLIENT=y           # DNS64 para IPv4 mapping

# Power Management
CONFIG_PM_ENABLE=y                         # Habilitar power management
CONFIG_PM_DFS_INIT_AUTO=n                  # NO auto-init DFS (manual a 80MHz)
CONFIG_FREERTOS_USE_TICKLESS_IDLE=y        # Light sleep automático
CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=3   # 3 ticks antes de dormir
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_80=y       # CPU fija a 80 MHz
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ=80

# mbedTLS - Thread Security
CONFIG_MBEDTLS_CMAC_C=y                    # CMAC para MLE
CONFIG_MBEDTLS_SSL_PROTO_DTLS=y            # DTLS para CoAP
CONFIG_MBEDTLS_KEY_EXCHANGE_ECJPAKE=y      # ECJPAKE para commissioning
CONFIG_MBEDTLS_ECJPAKE_C=y

# Console Output
CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y       # USB Serial/JTAG para logs
```

### Dataset de Thread (Commissioning)

El proyecto utiliza **auto-start** con dataset pre-configurado almacenado en NVS. Para provisionar un nuevo dispositivo:

**Archivos requeridos en NVS:**
- Dataset activo (hex string) obtenido del Border Router con el comando en el CLI `dataset active -x`

**Configuración mediante CLI:**
1. Obtener dataset del Border Router: `dataset active -x`
2. En el SED: `dataset set active <HEX_STRING>` 
3. Guardar con: `dataset commit active`

---

## Estructura de Datos del Sensor

La estructura `sensor_data_t` define el formato exacto de los datos transmitidos al Border Router. **Esta estructura DEBE coincidir exactamente con la estructura esperada por el BR.**

```c
typedef struct {
    char device_id[16];        // 16 bytes: Device ID único (ej: "sensor_A1B2C3")
    float temperature;         // 4 bytes: Temperatura calibrada en °C
    float pressure;            // 4 bytes: Presión atmosférica en hPa
    float humidity;            // 4 bytes: Humedad relativa compensada en %
    float gas_concentration;   // 4 bytes: Resistencia de gas en Ω (VOC)
} sensor_data_t;               // Total: 52 bytes
```

**Formato de transmisión:**
- **Content-Type**: `application/octet-stream` 
- **Payload size**: Exactamente 52 bytes 
- **Device ID**: String null-terminated, padding hasta 16 bytes

**Ejemplo de datos:**
```
Device ID:       "sensor_A1B2C3\0\0\0\0"  (16 bytes)
Temperature:     17.93°C                  (float: 0x418FD70A)
Pressure:        1013.25 hPa              (float: 0x447D9400)
Humidity:        52.40%                   (float: 0x42513333)
Gas Resistance:  125432 Ω                 (float: 0x47F53800)
```

---

## Comandos de Compilación y Flash

### Setup del entorno

```bash
# Instalar ESP-IDF v5.x y configurar environment
. $IDF_PATH/export.sh

# Verificar versión (debe ser 5.x)
idf.py --version
```

### Build completo

```bash
# Limpiar completamente (recomendado tras cambios en sdkconfig)
idf.py fullclean

# Build del proyecto
idf.py build

# Ver tamaño de binario y uso de memoria
idf.py size
```

### Flash y monitoreo

```bash
# Flash completo (bootloader + particiones + app)
idf.py -p /dev/ttyUSB0 flash

# Solo app (más rápido para re-flash)
idf.py -p /dev/ttyUSB0 app-flash

# Flash y monitorear logs
idf.py -p /dev/ttyUSB0 flash monitor

# Solo monitorear (sin flash)
idf.py -p /dev/ttyUSB0 monitor

# Salir del monitor: Ctrl + ]
```

### Configuración interactiva

```bash
# Abrir menuconfig (TUI para sdkconfig)
idf.py menuconfig

# Navegar a OpenThread settings:
# Component config → OpenThread → ...

# Navegar a Power Management:
# Component config → Power Management → ...
```

### Troubleshooting de build

```bash
# Borrar NVS y flash completo (factory reset)
idf.py -p /dev/ttyUSB0 erase-flash

# Reconstruir componentes managed
idf.py reconfigure

# Forzar descarga de dependencias
rm -rf managed_components
idf.py reconfigure
```

---

## Dependencias Externas

### Managed Components (ESP Component Registry)

```
espressif/esp_ot_cli_extension  - Comandos CLI extendidos (TCP, UDP, iperf)
espressif/led_strip             - Control de LED para indicación de estado
espressif/iperf                 - Testing de rendimiento de red
esp-idf-lib/bme680              - Driver del sensor BME680
esp-idf-lib/i2cdev              - Abstracción de I2C para esp-idf-lib
```

Actualizar con: `idf.py reconfigure` (descarga automática según `main/idf_component.yml`)

### Componentes OpenThread Internos

```
esp_openthread                  - Stack OpenThread para ESP32-C6
esp_openthread_cli              - OpenThread CLI interactivo
esp_openthread_netif_glue       - Integración con ESP-NETIF
ot_led                          - Componente de LED para indicación (path local)
```

---

## Estructura de Archivos Clave

```
Thread_SED/
├── main/
│   ├── esp_ot_cli.c              # Entry point, app_main(), creación de tareas
│   ├── esp_ot_config.h           # Config OpenThread (UART, radio, NVS)
│   ├── sensor_task.c             # BME680 reading loop (30s interval)
│   ├── sensor_task.h             # Header de sensor task
│   ├── sensor_calibration.h      # Offset temperatura (5.0°C) y humedad
│   ├── sensor_data.h             # struct sensor_data_t (52 bytes)
│   ├── coap_client.c             # Cliente CoAP POST a Border Router
│   ├── coap_client.h             # Header de CoAP client
│   ├── power_config.c            # Config PM (80 MHz sin DFS)
│   ├── power_config.h            # Header de power management
│   ├── idf_component.yml         # Dependencias managed (BME680, i2cdev)
│   └── CMakeLists.txt            # Build config (SRCS, REQUIRES)
├── managed_components/           # Componentes descargados automáticamente
│   ├── esp-idf-lib__bme680/      # Driver BME680 v1.0.7
│   ├── esp-idf-lib__i2cdev/      # I2C device abstraction
│   ├── espressif__esp_ot_cli_extension/  # CLI extensions
│   ├── espressif__led_strip/     # LED control
│   └── espressif__iperf/         # Network performance testing
├── build/                        # Directorio de build (generado)
├── sdkconfig.defaults            # Configuración OpenThread, PM, mbedTLS
├── partitions.csv                # Layout de flash (nvs, phy_init, factory)
├── CMakeLists.txt                # Root CMake config
├── README.md                     # Este documento
├── CLAUDE.md                     # Instrucciones para Claude Code
└── SED_MASTER_GUIDE.md           # Guía maestra completa (legacy)
```

---

## Troubleshooting

### Problemas de Sensor BME680

| Problema | Solución |
|----------|----------|
| `ESP_ERR_INVALID_STATE` al inicializar I2C | Cambiar a GPIO 22/23. GPIO 0-7 están en dominio LP y causan conflicto con Thread light sleep. Ver `sensor_task.c` líneas 26-27 |
| "clear bus failed" durante operación | Mismo problema LP domain. Usar GPIO 10-23 para I2C |
| I2C timeout o NACK errors | Verificar: (1) Pull-ups 4.7kΩ en SDA/SCL, (2) Dirección I2C correcta (0x76 vs 0x77), (3) Alimentación 3.3V estable |
| Lecturas = 0.00 en todos los campos | Sensor no inicializado o en soft-reset. Esperar 2-3 ciclos de medición (60-90s) para estabilización |
| Temperatura ~5-7°C más alta que ambiente | Normal por calor interno. Aplicar calibración con offset en `sensor_calibration.h:49` |
| Humedad incorrecta tras cambiar offset temp | Compensación automática Magnus-Tetens. Verificar que `apply_sensor_calibration()` se ejecute |

### Problemas de Red Thread

| Problema | Solución |
|----------|----------|
| `state` muestra "detached" continuamente | (1) Verificar Border Router activo como "leader", (2) Dataset correcto y completo, (3) Mismo canal y PAN ID |
| No puede unirse a red existente | `factoryreset` → `dataset set active <HEX>` con dataset COMPLETO del BR → `ifconfig up` → `thread start` |
| Device reboots tras `thread start` | (1) Alimentación insuficiente (<500mA), (2) Batería descargada, (3) Stack overflow (aumentar en `xTaskCreate()`) |
| "CoAP error 13 (OT_ERROR_INVALID_STATE)" | CoAP stack no inicializado. Verificar `otCoapStart()` en `coap_client.c:184` |
| Ping a BR timeout | (1) Verificar role ≥ CHILD, (2) Verificar dirección IPv6 correcta del BR (mesh-local EID) |

### Problemas de Build/Flash

| Problema | Solución |
|----------|----------|
| "component not found: bme680" | `idf.py reconfigure` para descargar managed components |
| mbedTLS errors (CMAC, ECJPAKE) | Verificar `sdkconfig.defaults` líneas 12-17. `idf.py fullclean && idf.py build` |
| Stack overflow en sensor_task | Aumentar stack: `xTaskCreate(sensor_task, ..., 8192, ...)` en `esp_ot_cli.c:154` |
| Flash fails con "invalid header" | `idf.py -p PORT erase-flash` → `idf.py -p PORT flash` (full erase + reflash) |
| No output serial tras flash | Cambiar modo console en menuconfig: `Component config → ESP System Settings → Channel for console output` |

### Problemas de Power Management

| Problema | Solución |
|----------|----------|
| System freeze tras habilitar PM | NO usar CPU 40 MHz. Usar 80 MHz mínimo (`sdkconfig.defaults:84-85`). Flash controller requiere ≥80 MHz |
| Consumo de corriente muy alto (~100 mA constante) | (1) Light sleep no activo, verificar `CONFIG_FREERTOS_USE_TICKLESS_IDLE=y`, (2) Task bloqueando sleep (logging continuo) |
| I2C errors tras habilitar light sleep | GPIO 6/7 usados para I2C (dominio LP). Cambiar a GPIO 22/23 |

---

## Comandos OpenThread CLI

Una vez flashed el dispositivo, el CLI de OpenThread está disponible vía USB Serial/JTAG (115200 baud).

### Setup Inicial de Red

**Unirse a red existente (caso común):**
```
> factoryreset                     # Borrar configuración anterior
> dataset set active 0e080000...   # Pegar HEX completo del Border Router
Done
> ifconfig up
Done
> thread start
Done
> state                            # Verificar conexión
child                              # Debe mostrar "child" o "router"
> ipaddr                           # Ver direcciones IPv6 asignadas
fd00:db8:a0:0:1234:5678:9abc:def0
fe80::1234:5678:9abc:def0
```

**Crear nueva red (primer dispositivo):**
```
> factoryreset
> dataset init new                 # Genera dataset aleatorio
Done
> dataset commit active
Done
> ifconfig up
Done
> thread start
Done
> state
leader                             # Este dispositivo es el líder
> dataset active -x                # Copiar HEX para otros dispositivos
0e080000000000010000000300001335060004001fffe00208...
```

### Comandos de Diagnóstico

```
> state                            # Estado actual (disabled, detached, child, router, leader)
> role                             # Equivalente a state
> rloc16                           # RLOC16 address (identificador de routing)
> extaddr                          # Extended MAC address (EUI-64)
> ipaddr                           # Todas las direcciones IPv6
> ipaddr mleid                     # Mesh-local EID (para CoAP)
> channel                          # Canal 802.15.4 (11-26)
> panid                            # PAN ID de la red
> networkname                      # Nombre de la red Thread
> extpanid                         # Extended PAN ID
```

### Comandos de Conectividad

```
> parent                           # Info del parent (RLOC, Link Quality)
> neighbor table                   # Tabla de vecinos (routers adyacentes)
> child table                      # Tabla de hijos (solo para routers/leaders)
> router table                     # Tabla de routers en la red
> ping fd00:db8:a0:0::1            # Ping a Border Router
> counters                         # Contadores de TX/RX (IP, MAC, MLE)
> counters mac                     # Contadores detallados de MAC
```

### Comandos de Dataset

```
> dataset active                   # Mostrar dataset activo (human-readable)
> dataset active -x                # Exportar dataset en hex (para provisioning)
> dataset pending                  # Mostrar dataset pendiente (si existe)
> dataset set active <HEX>         # Importar dataset desde hex string
> dataset commit active            # Aplicar dataset pendiente como activo
> dataset clear                    # Borrar dataset pendiente
```

---

## Monitoreo y Debugging

### Logs Importantes a Monitorear

**Durante inicialización:**
```
I (1234) SENSOR_TASK: BME680 initialized successfully on attempt 1
I (1234) SENSOR_TASK: Starting periodic measurements every 30 seconds
I (1234) COAP_CLIENT: Waiting for Thread network to become operational...
I (5678) COAP_CLIENT: Thread network operational - Role: Child
I (5678) COAP_CLIENT: CoAP stack initialized successfully
I (5678) COAP_CLIENT: Border Router address: fd00:db8:a0:0::fc00:f800
```

**Durante operación normal:**
```
I (35234) SENSOR_TASK: Measurement #1:
I (35234) SENSOR_TASK:   Device ID:    sensor_A1B2C3
I (35234) SENSOR_TASK:   Temperature:  17.93 °C (raw: 22.93, offset: -5.00)
I (35234) SENSOR_TASK:   Pressure:     1013.25 hPa
I (35234) SENSOR_TASK:   Humidity:     52.40 % (raw: 42.66, compensated)
I (35234) SENSOR_TASK:   Gas Resist:   125432 Ω
I (35345) COAP_CLIENT: CoAP POST sent to Border Router
I (35450) COAP_CLIENT: CoAP response received: ACK (2.04 Changed)
I (35450) COAP_CLIENT: Statistics - Sent: 1, ACKed: 1, Failed: 0
```

**Tags de logs clave:**
- `SENSOR_TASK` - Inicialización y lecturas del BME680
- `COAP_CLIENT` - Transmisión CoAP y respuestas del BR
- `OPENTHREAD` - Eventos de la pila Thread (state changes, etc.)
- `PM` - Power management (si `CONFIG_PM_TRACE=y`)

### Verificación de Funcionamiento

**Checklist de sistema operacional:**
1. ✅ Sensor inicializado: "BME680 initialized successfully on attempt 1"
2. ✅ Thread conectado: "Role: Child" (o Router)
3. ✅ CoAP stack listo: "CoAP stack initialized successfully"
4. ✅ Border Router descubierto: "Border Router address: fd00:..."
5. ✅ Lecturas periódicas: "Measurement #N" cada 30 segundos
6. ✅ CoAP transmisiones exitosas: "CoAP response received: ACK"

**Comandos de verificación rápida:**
```
> state              # Debe ser "child" o "router" (no "detached")
> ping <BR_IPv6>     # Debe recibir respuesta en <50ms
> counters           # TxSuccess debe aumentar, TxFailure debe ser bajo
```

---

## Métricas de Rendimiento

### Uso de Memoria

**Flash (partición factory):**
- Tamaño total: 1.28 MB (0x140000)
- Binario app: ~850 KB (depende de build y log level)
- Margen disponible: ~430 KB para features adicionales

**RAM:**
- Task stacks: 18 KB (sensor: 4KB, CoAP: 4KB, OpenThread: 10KB)
- Heap libre: ~120 KB tras inicialización (depende de OpenThread buffers)
- Queue sensor: 260 bytes (5 × 52 bytes)

**NVS (partición nvs):**
- Tamaño: 24 KB (0x6000)
- Uso OpenThread: ~6-8 KB (dataset, credenciales, estado de red)
- Margen: ~16 KB para datos de aplicación

### Consumo de Energía

**Perfil de consumo (ciclo de 30 segundos):**
- Light sleep: 2-3 mA durante 29.5s → 0.016 mAh
- Thread poll: 50 mA durante 200ms → 0.003 mAh
- Sensor read: 30 mA durante 150ms → 0.001 mAh
- Gas heater: 150 mA durante 150ms → 0.006 mAh
- CoAP TX: 60 mA durante 100ms → 0.002 mAh
- **Total por ciclo**: 0.028 mAh

**Consumo promedio**: 3.4 mA

**Vida de batería estimada (LiPo 80% DoD):**
- 2000 mAh → 19.8 meses (~1.65 años)
- 2500 mAh → 24.8 meses (~2.07 años)
- 3000 mAh → 29.8 meses (~2.48 años)

### Latencias de Red

**Tiempos típicos (red Thread estable):**
- Thread join: 5-15 segundos (desde `thread start` hasta role=CHILD)
- CoAP POST → ACK: 50-150 ms (depende de hop count al BR)
- OpenThread poll: 200-300 ms (wakeup → sync → sleep)

---

## Notas de Desarrollo

### Primera Configuración

1. **Hardware I2C** en `main/sensor_task.c` (líneas 26-27):
   - Usar **GPIO 22 (SDA)** y **GPIO 23 (SCL)**
   - Evitar GPIO 0-7 (dominio Low-Power, conflicto con Thread sleep)
   - Pull-ups 4.7kΩ requeridos (generalmente en módulo BME680)

2. **Dirección I2C del sensor** en `main/sensor_task.c` (línea 28):
   - Verificar con multímetro o documentación del módulo (0x76 vs 0x77)
   - Modificar `BME680_I2C_ADDR` según hardware específico

3. **Dataset de Thread**:
   - Obtener del Border Router: `dataset active -x`
   - Copiar HEX completo (no truncar)
   - Configurar en SED con: `dataset set active <HEX>`

### Primer Arranque

Cuando el dispositivo arranca por primera vez (o tras `factoryreset`):

1. OpenThread inicia en estado "disabled":
```
I (1234) OPENTHREAD: OpenThread initialized
I (1234) OPENTHREAD: State changed: Disabled
```

2. Se requiere configuración manual del dataset:
```
> dataset set active 0e080000...   # Pegar dataset del BR
Done
> ifconfig up
Done
> thread start
Done
> state
joining...                          # Transitorio
> state
child                               # Conectado exitosamente
```

3. Tras primer arranque exitoso, dataset se guarda en NVS:
```
I (5678) OPENTHREAD: Network credentials saved to NVS
```

4. Siguientes reinicios arrancan automáticamente (CONFIG_OPENTHREAD_AUTO_START=y):
```
I (1234) OPENTHREAD: Auto-start enabled, loading dataset from NVS
I (2345) OPENTHREAD: State changed: Child
```

### Modificación del Intervalo de Sensor

Para cambiar de 30s a otro intervalo (ej: 60s para mayor batería):

1. **Archivo**: `main/sensor_task.c` línea 31:
```c
#define SENSOR_READ_INTERVAL_MS  60000  // Cambiar a 60 segundos
```

2. **Archivo**: `sdkconfig.defaults` línea 48:
```ini
CONFIG_OPENTHREAD_POLL_PERIOD=60000  # DEBE coincidir con sensor interval
```

3. **Rebuild completo**:
```bash
idf.py fullclean && idf.py build
```

**Importante**: Poll period y sensor interval DEBEN estar sincronizados para optimizar batería.

### Modificación de Calibración de Temperatura

Si tienes termómetro de referencia para calibración más precisa:

1. Colocar sensor y termómetro en misma ubicación, esperar 30 min estabilización
2. Observar lectura "raw" del sensor en logs: `Temperature: X.XX °C (raw: YY.YY, offset: ...)`
3. Calcular nuevo offset: `offset = temperatura_raw - temperatura_termómetro`
4. **Archivo**: `main/sensor_calibration.h` línea 49:
```c
#define BME680_TEMP_OFFSET_C   6.5f  // Ejemplo: si offset calculado es 6.5°C
```
5. Rebuild y flash
6. Verificar que temperatura calibrada coincida con termómetro: `Temperature: XX.XX °C`

**Nota**: La humedad se compensa automáticamente según el nuevo offset de temperatura (Magnus-Tetens).

---

## Créditos

**Proyecto base:**
- OpenThread CLI Example de Espressif Systems (ESP-IDF v5.x)
- BME680 driver de esp-idf-lib (UncleRus)
- OpenThread stack del Thread Group / Google Nest

**Desarrollado por:**
- Roberto Negrete Román y Jorge Ramírez Cárdenas
- Como parte de proyecto Artemis para la materia Practicum II de la Universidad Anáhuac México

## Referencias Técnicas

### Documentación Oficial

- [ESP32-C6 Technical Reference Manual](https://www.espressif.com/sites/default/files/documentation/esp32-c6_technical_reference_manual_en.pdf)
- [ESP-IDF OpenThread Guide](https://docs.espressif.com/projects/esp-idf/en/latest/esp32c6/api-guides/openthread.html)
- [OpenThread CLI Reference](https://github.com/openthread/openthread/blob/master/src/cli/README.md)
- [BME680 Datasheet](https://www.bosch-sensortec.com/products/environmental-sensors/gas-sensors/bme680/)
- [CoAP RFC 7252](https://datatracker.ietf.org/doc/html/rfc7252)
- [Thread 1.3 Specification](https://www.threadgroup.org/support#specifications)

### Repositorios Relacionados

- ESP Thread Border Router: https://github.com/espressif/esp-thread-br
- OpenThread: https://github.com/openthread/openthread
- esp-idf-lib: https://github.com/UncleRus/esp-idf-lib
- ESP-IDF Components: https://components.espressif.com/

## Contacto y Soporte

Favor de contactarme creando un issue o mandandome un correo al correo roberto-ne-ro@hotmail.com
