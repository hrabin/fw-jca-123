# About

GSM GPS car alarm system JCA-123 bootloader and application.

Designed for HW https://github.com/hrabin/hw-jca-123.git

Currently work in progress, but basic functionality works:

 * Traccar communication
 * SMS commands and responses
 * FW OTA upgrade - TBD

# STM32 based firmware

Minimal requirements:

 * Linux compatible OS
 * arm-none-eabi-gcc

For MCU programming you will need ST-Link HW.

# Project structure

Current setup for CPU STM32G4xx.

```
├── app                 # application main directory
│   ├── cms             # security-center communication (SIA over IP)
│   ├── tracer          # tracking (H02 protocol, track point storage)
│   └── build           # application build directory
├── bootloader          # bootloader main directory
│   └── build           # bootloader build directory
├── doc                 # device documentation
├── hw                  # hardware definitions
├── lib                 # additional libraries
│   ├── nmea            # NMEA-0183 sentence parser
│   └── pdu             # library for PDU manipulation
├── modem               # modem subsystem (AT commands, SMS, UDP transport)
├── net                 # platform-independent IP/UDP primitives
├── sdk                 # submodule (fw-stm32-sdk.git)
│   ├── common          # universal libraries
│   ├── doc             # MCU documentation
│   ├── drv_*           # drivers
│   ├── hal             # HW abstraction layer (universal)
│   ├── freertos        #
│   └── stm32           # STM32 related source files
│       ├── CMSIS       #
│       │   ├── device  # MCU definitions
│       │   ├── inc     # stm32 core definitions
│       │   ├── linker  # linker files
│       │   └── src     # stm32 core sources
│       └── STM32*      # submodules (STMicroelectronics)
├── tests               # host-side unit tests
└── ut
    ├── app_container   # tool for build FW container
    ├── app_crc         # tool for FW crc calculation
    ├── common          # common for tools
    └── upload          # tool for FW uplad using serial port

```

# Build

## Prepare

Tools installation i.e. Debian based OS :

```
$ apt install gcc-arm-none-eabi
```

Flashing tools install:

```
$ apt install stlink-tools
```

Update submodules
```
$ git submodule update --init --recursive
```

## Application

```bash
$ cd ./app
$ make
$ make flash
```

## Bootloader

```bash
$ cd ./bootloader
$ make HW_ADDR=0x100001
$ make flash
```

Note: For successful programming you need to flash app first and then bootloader.

# Function

TODO

## Command help
```
AT: send AT-command
AUTH: authorize channel AUTH="pass"
EXT: send cmd to extension module
CFG: CFG=<n>[,"value"]
DL: set debug level[,select]
ECHO: get/set modem echo
GPS: get GPS coordinates
HELP: Show this help text
HIBERNATE: enter low power mode [=<off>[,<on>[,<mode>]] min]; 0=off, mode 0=temp 1=once 2=fixed
IO: get IO state
LOCK: lock pulse
UNLOCK: unlock pulse
NET: Get network info
REBOOT: REBOOT=<n>
RTC: get RTC time
SET: switch to set
STATUS: Get status info
UNSET: switch to unset
UPDATE: request to update FW from server
VER: Request product information
```

## Configuration

Command 'cfg".

* `CFG` read all accessible cfg according to authorization level
* `CFG=<n>` for read one item
* `CFG=<n>,"value"` for write item, i.e `CFG=11,"internet"` for APN setup

See `app/cfg_table.c` for details.

# BLE

Supports BLE JDY-25M module.

Requires set AT+BAUD set to 115200 (default).

 * check version `EXT=AT+VERSION` (tested on `+VERSION=JDY-25M-V1.731`)
 * Set pin `EXT=AT+PIN123456`.
 * Set binding mode `EXT=AT+TYPE2`.

