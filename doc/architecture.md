# JCA-123 Firmware — Architecture & Development Orientation

STM32G473 (Cortex-M4F) firmware for the JCA-123 GSM/GPS car alarm.

- **Device:** `JCA-123` · **Version:** see `app/version.mk` (currently `0.5.2`)
- **Scope of this document:** the `app/` application and the sibling source trees it
  compiles against (`hw/`, `modem/`, `net/`, `lib/`, `sdk/`, `ut/`). Bootloader is
  covered only structurally.
- **Status of claims:** statements marked *(verified)* were confirmed by running a
  command or reading the source during authoring; everything else is source reading.
  Re-check volatile facts (version, line numbers) after significant changes.

---

## 1. Overview

Bare-metal application on top of **FreeRTOS via CMSIS-RTOS2**, written in C, built with
`-Os`, using per-task static allocation and a task-registered watchdog. There are two
independent build products in the repository:

- `app/` — the application firmware.
- `bootloader/` — a separate image (built with `BOOT=1` and a different linker script),
  flashed after the application.

Functional capabilities present in the tree:

- GPS tracking / position reporting to a server (Traccar-compatible), with **H02** and
  **SIA-DC-09** protocol backends.
- Security-center reporting (**SIA over IP**) over UDP.
- **SMS** command and response handling.
- **BLE** (JDY-25M) command channel.
- Command console over UART.
- Subsystems: shock detection, analog/battery, power management, IO, CAN (stub),
  event log with flash-backed memory, OTA update (scaffolding; AES noted unused).

---

## 2. Repository layout

```
fw-jca-123/
├── app/            application firmware
│   ├── cms/        security-center comms (cms_main.c engine + cms_sia_ip.c codec)
│   ├── tracer/     tracking (tracer.c engine + tracer_h02.c / tracer_sia.c backends)
│   └── build/      app build output (gitignored)
├── bootloader/     bootloader firmware
├── doc/            documentation (this file, datasheets)
├── hw/             hardware definitions (hardware.h, pcb_jca123-01.h)
├── lib/            nmea/ (NMEA-0183 parser), pdu/ (SMS PDU codec, submodule)
├── modem/          modem subsystem (AT engine, BG95 driver, SMS, UDP)
├── net/            platform-independent IP/UDP primitives
├── sdk/            submodule (fw-stm32-sdk.git): hal/, common/, drv_g4/,
│                   stm32/ (CMSIS + STM32G4 HAL), freertos/
├── tests/          host-side (x86) unit tests
└── ut/             host tools: app_crc, app_container, upload
```

Submodules (`.gitmodules`): `sdk` and `lib/pdu`. FreeRTOS, the STM32 HAL, and the CMSIS
core are vendored **inside** `sdk/stm32/`, not as separate submodules.

The application is **not self-contained**: `app/Makefile` references sibling directories
via `../hw`, `../modem`, `../net`, `../lib`, `../sdk`, `../ut`. Build the app from inside
`app/` with the tree intact.

### Key application modules

| Area | Files |
|------|-------|
| Task glue / entry | `main.c`, `app.c`, `app.h` |
| Command console | `cmd.c`, `cmd.h`, `access.h`, `text.c` |
| Configuration | `cfg.c`, `cfg_table.c`, `cfg_table.h` |
| Events | `event.c`, `event_buf.c`, `event_memory.c` |
| Arm/disarm + alarm | `section.c`, `system.c`, `system_input.c`, `alarm.c` |
| I/O, power, analog | `inp.c`, `out.c`, `power.c`, `analog.c` |
| GPS | `gps.c`, `gps_io.c` |
| Modem/network façade | `net.c`, `sms_processing.c`, `server.c` |
| Storage/flash | `storage.c` |
| OTA | `update.c` |
| Extension module / CAN | `extmod.c`, `can.c` |
| Tracking | `tracer/tracer.c`, `tracer/tracer_h02.c`, `tracer/tracer_sia.c`, `tracer/tracer_buffer.c` |
| Security center | `cms/cms_main.c`, `cms/cms_sia_ip.c` |

---

## 3. Build & toolchain

### Prerequisites

- `arm-none-eabi-gcc` (verified present: 14.2.1)
- `st-flash` / `stlink-tools` for flashing (**not installed in CI/dev containers**;
  recipes are `-`-prefixed, so a missing `st-flash` fails silently)

### Application firmware

```bash
cd app
make                 # build/JCA-123-0.5.2.elf + .hex + .bin (+ _crc.hex)
make flash           # st-flash write of _crc.hex
make deploy          # wraps _crc.hex through ut/app_container → _container.hex (OTA)
```

Build graph highlights:

- Toolchain/flags come from `sdk/sdk_stm32g473.mk` (included by `app/Makefile`):
  `-mcpu=cortex-m4 -mthumb -mfpu=fpv4-sp-d16 -mfloat-abi=hard`, `-Os`,
  `-Wall -fdata-sections -ffunction-sections`, `-specs=nano.specs`.
- Linker script: `sdk/stm32/CMSIS/linker/STM32G473RCTx.ld` (app) /
  `STM32G473RCTx-boot.ld` (bootloader, `BOOT=1`).
- Objects are collected flat into `app/build/` via `$(notdir)` + `vpath`.
- `app/Makefile` defines `-DMAIN_DEBUG=$(DEBUG) -DBOOTLOADER=0 -DLOG_ENABLE=1 -DLOG_LOCK=1`.
- The `.hex` rule pipes through `ut/app_crc` to emit `JCA-123-0.5.2_crc.hex`; `deploy`
  wraps that through `ut/app_container` (both tools are built on demand).
- Parallelism is forced on: `MAKEFLAGS += "-j $(shell nproc)"`.

### Host unit tests (no hardware required)

```bash
cd tests
make test            # build + run the suite
```

Plain `gcc`, no framework. `tests/Makefile` builds `build/test_runner` from
auto-discovered `test_*.c` + `test_main.c` + `mock_rtc.c`, plus the modules under test.
`tests/stubs/` shadows embedded headers (`common.h`, `os.h`, `platform_setup.h`, `log.h`,
`cfg.h`, `const.h`) so embedded code compiles on the host. Tests self-register via
`__attribute__((constructor))`; assertions `ASSERT` / `ASSERT_EQ` / `ASSERT_STREQ`.

**Current result: 167/167 pass, exit 0** *(verified)*.

Modules with host tests: `nmea`, `parse`, `buf`, `util`, `text_lib`, `pdu`,
`cms_sia_ip`, `tracer_h02`, `tracer_sia`, `modem`, `modem_at`, `modem_bg95`
(DNS URC parsing), `multi_sms`, `net/net_target` (target string parsing).

**Coverage gap:** the rest of `app/`, all of `hw/`, `sdk/hal`, `sdk/drv_g4`,
`net/udp.c` (linked into the runner but not asserted on), and 3 of the 7 `modem/`
translation units have **no host tests**.
`tests/README.md`'s "Modules under test" section is out of date.

> Note: `tests/test_pdu.c` contains a "bug discovery" comment block (around line 478)
> claiming those tests fail by design. That comment is **stale** — the four tests pass.
> Do not treat it as a known failure.

### Hardware-free iteration loop

1. Change code.
2. `cd tests && make test` for any logic covered by host tests.
3. `cd app && make` for compile/link verification.

Real end-to-end verification (modem, GPS, SMS, BLE, OTA) requires hardware: a UART
console and ST-Link.

---

## 4. Runtime model

### Tasks (`app/main.c`)

| Task | Cadence | Work |
|------|---------|------|
| `task_timer` | 100 ms, precise | LED/siren tick, `system_tick`, `alarm_tick`, `gps_tick` |
| `task_app_fast` | ≤10 ms | `io_task`, `analog_task`, `system_task`, `gps_task`, `shock_task`; also one-shot `cmd_init()` + `app_main_init()` |
| `task_app_slow` | ≤1 s | input edge detection, LED state machine, `power_task`, `storage_maintenance`, `tracer_task`, `event_task`, `ble_task`, `modem_main_data_rx_process` |
| `task_app_comm` | >1 s | `_reinit_task`, time sync, `modem_main_task`, `gps_maintenance`; then, gated on `MODEM_MAIN_STATE_NET_OK`: `tracer_comm_process`, `cms_main_process`, `event_comm_task`, `sms_process`, `update_task` |
| `task_app_modem` | high rate | `modem_main_uart_rx_task` |

All tasks are created statically (`OS_TASK_DEF_STATIC` / `OS_TASK_CREATE_STATIC`) and
register with the watchdog (`wdog_task_register` + `wdog_task_feed`).

### Concurrency

- A single shared SPI mutex, `spi1_mutex` (declared in `main.c`), guards flash and shock.
- Other shared state relies on single-writer discipline and "atomic pointer update"
  patterns (e.g. the event ring in `event.c`) rather than locks.
- `OS_*` macros in `sdk/hal/os_rtos.h` and `os_task.h` wrap CMSIS-RTOS2:
  `OS_DELAY(ms)`, `os_timer_get()` (milliseconds), `OS_MUTEX_*`, `OS_SEMAPHORE_*`,
  `OS_PRINTF`, `OS_FLUSH`.

### Boot sequence

```
main()
 ├─ sys_init / sys_clock_config / sys_run
 ├─ wdog_init / wdog_run
 ├─ gpio_init, HW_LED_INIT, log_init, tty_init(_tty_rx_parser)
 ├─ app_init()                 # LED + siren machines
 ├─ app_main_init()            # ordered subsystem init:
 │     storage, cfg, power, io, can, modem_main, event, tracer,
 │     shock, analog, system, gps, ble → net_init() → cms_init()
 ├─ OS_INIT() + create 5 tasks + OS_MUTEX_INIT(spi1_mutex)
 └─ OS_START()
```

---

## 5. Core data flows

### 5.1 Inbound commands — three entry points, one dispatcher

| Source | Path | Initial auth |
|--------|------|--------------|
| UART | `main_cmd_process()` → `cmd_process_text()` | `ACCESS_SYSTEM` (see §7) |
| Extension module | `_ext_rx_parser()` → `cmd_process_text()` | `ACCESS_NONE`, raised by `AUTH` |
| SMS | `sms_process()` → `sms_parse()` → `cmd_sms_process()` → `cmd_process_text()` | `ACCESS_NONE`, raised by a password prefix |

`cmd_process_text()` resolves a command through `_find_cmd()` over `_CMD_TABLE`
(`cmd.c`), a table of `CMD_DEF(name, get_fn, set_fn, flags, min_auth, help)`. Commands
may be chained with `;`. A command whose `min_auth` exceeds the caller's auth is
invisible and yields "UNKNOWN COMMAND". `_find_cmd()` also accepts unique abbreviations.

### 5.2 Events

`event_create(id, source)` pushes to a small in-RAM ring. `event_task` (slow) then:

1. persists the event via `event_memory_store()`;
2. reads the per-group routing config `CFG_ID_EVENT_SETUP_<group>` and fans out to
   SMS (`event_buf`), voice (stubbed), and CMS (`cms_new_event`);
3. applies a local reaction via `system_event()`.

`event_comm_task` (comm) drains the SMS buffer and sends.

### 5.3 Tracking (`app/tracer/`)

- `tracer_task` samples GPS on a configurable period, stores points into a flash ring
  buffer (`tracer_buffer`, 32-byte records, 1 MB region), and marks delivery.
- `CFG_ID_TRACER_PARAM` (`CFG=21`) is `<unit_id>,<period>,<period_roaming>,<wait_time>,
  <protocol>,<start_speed>,<send_mode>,<start_mode>`. With `period == 0` the store
  interval becomes dynamic: up to `TRACER_PERIOD_DYNAMIC_MAX` (30 s), but a change of
  the movement direction reported by `shock_movement_direction()` stores a point right
  away, no sooner than `TRACER_PERIOD_DYNAMIC_MIN` (1 s) after the previous one.
  `period_roaming` is unused in that mode.
- `shock_movement_direction()` (`sdk/hal/shock.c`) quantizes the high-pass filtered
  horizontal acceleration into 8 sectors of 45 deg, or `SHOCK_DIRECTION_NONE` when
  `SHOCK_MOVE_TRESHOLD` is not reached. The horizontal plane is derived from the axis
  gravity pulls along, so the board orientation is irrelevant; only a change of the
  value drives the tracer.
- The direction is an average over `SHOCK_MOVE_WINDOW` samples (16 x 10 ms), not a
  single sample, which is what keeps a bump or a glitch from reading as a turn: the
  mean of the movement vector over the window is quantized, and the threshold is
  applied to that mean. One window of latency is the price. The alarm/shock path
  (`shock_detected()`, `diff_avg`) is not filtered and is unchanged.
- `tracer_comm_process` builds a packet and sends it with `net_udp_tx`.
- The protocol backend is a vtable (`tracer_proto_t` in `tracer_proto.h`) selected in
  `pfunc_reinit()`; `tracer.c` is designed not to change when a protocol is added.

### 5.4 Security center (`app/cms/`)

- `cms_new_event` enqueues into a private `event_buf` (32 slots).
- `cms_main_process` drains it through a `cms_proto_t` vtable (SIA-IP), with an
  ack/retry/timeout state machine (`CMS_RETRY_DEFAULT = 5`, `CMS_WAIT_TMOUT = 10 s`).

### 5.5 Inbound UDP

A single registered callback `net_udp_rx()` dispatches, in order, to
`tracer_packet_rx`, `update_packet_rx`, then `cms_udp_rx`.

---

## 6. Extension points

**New command**
1. Add a row to `_CMD_TABLE_VALUES` in `cmd.c`:
   `_CMD("NAME", get_fn, set_fn, 0, ACCESS_*, "help text")`.
2. Implement the handler(s). Authorization is enforced by the table's `min_auth`.

**New config item**
1. Add an enum value to `cfg_id_e` in `cfg_table.h`.
2. Add a row to `CFG_TABLE[]` in `cfg_table.c` with read access, write access, and a
   default string.
3. Persisted per-id as a 64-byte checksummed record at `id * 64` in the config flash
   region (`cfg.c`). IDs are bounded by the flash region size.

**New tracker protocol**
1. Implement a `tracer_proto_t` instance in a new `.c` under `app/tracer/`.
2. Add an enum value and a `pfunc_reinit()` case in `tracer.c`.

**New CMS protocol**
1. Implement a `cms_proto_t` instance.
2. Add an enum value and a `_proto_select()` case in `cms_main.c`.

**New event**
1. Append to the `EVENT_ID_*` enum in `event.h`. The enum order is a wire/config
   contract — **append only**, never reorder.

---

## 7. Conventions & gotchas

- **Types:** `u8/u16/u32/s16/s32`, `ascii`, `bool`; `BIT(n)` for flags.
- **Buffers:** `buf_t` wrapping `(ptr, len, size)`; `buf_def()` for stack buffers,
  `buf_init()` for dynamic. `buf_append*` **silently truncates** on overflow rather than
  signalling an error.
- **Logging:** `LOG_DEF("TAG")` per file; levels via the `DL` command; `LOG_ENABLE` /
  `LOG_LOCK` compile gates.
- **Feature gates:** `NO_CMS`, `TRACER_SIA`, `MAIN_DEBUG`, `DEVICE_HAS_SHOCK_START`.
- **Flash layout** is compile-time checked: `storage.c` `#error`s if the
  config (128 KB) + GPS (1 MB) + event (512 KB) regions overrun the firmware base at
  `4 MB − 256 KB`.
- `OS_TASK_DEF_STATIC` (`sdk/hal/os_task.h`) assigns `.stack_size` twice in its
  initializer — harmless (last wins) but confusing.
- The `fullflash` target references `boot.hex` in the app directory, but no rule
  produces that path — stale target.
- The command result buffer is a single static 2048-byte buffer guarded by a semaphore
  (`cmd_get_buf` / `cmd_return_buf`). A handler that calls `cmd_get_buf()` again would
  deadlock. Large dumps (e.g. `CFG` with no argument listing every readable item) can
  exceed the buffer and be truncated silently.

---

## 8. Observations & risk notes

These are behaviours worth an explicit decision, not necessarily defects.

- **UART is pre-authorized as `ACCESS_SYSTEM`.** `main.c` initializes
  `_uart_access.auth = ACCESS_SYSTEM`, and the expiry check only revokes it after a
  **1-hour idle gap** (`ACCESS_UART_TIMEOUT`), refreshing the timestamp on every
  command. Within that window the UART exposes system commands (`AT`, `MODEM`, `DL`,
  `DBG`, `BLE`) — including, at debug level > 2, a menu with reboot / OTA / deep-sleep.
  This is likely intended as a factory/service port, but it is a real trust boundary.
- **SMS authentication is password-prefix only; the phone number is not checked.**
  `cmd_sms_process` ignores its `phone_num` argument (there is a
  `// TODO: detect access by phone_num ?`). Password matching uses a case-insensitive
  **prefix** compare, so trailing characters after a valid password are treated as the
  command. Defaults ship as `admin` and `uhlokRopnude` (`cfg_table.c`).
- **The extension module channel is tighter:** starts at `ACCESS_NONE`, requires `AUTH`, has a 120 s idle
  timeout, and is revoked on disconnect.
- **Ownership smells already marked in-tree:** no mutex around AT RX
  (`modem_at.c` TODOs); `cfg_read_static()` returns a single static buffer
  (not reentrant); no inbound-SMS loop detection (`sms_processing.c`).
- **Live `#warning`s:** `gps_io.c` ("missing GNSS HW"), `update.c` ("TODO: AES unused"),
  `main.c` (MAIN_DEBUG, and "remove this debug command set").

### TODO/FIXME inventory

`app/system.c` (`system_int_state`), `cfg_table.c` (SIM PIN unused), `update.c`
(AES unused), `tracer/tracer.c` (signalization), `sms_processing.c` (loop detection),
`section.c` (multi-section support, `SET_PART` state), `cfg.c` (content validation),
`cmd.c` (password rules, phone-number auth), `modem/modem_at.c` (RX mutex ×2),
`modem/modem_bg95.c` (RX semaphore, statistics), `modem/modem_sms.c` (coding
table), `modem/modem_main.c` (jamming reaction), `lib/pdu/pdu.c` (UTF-8 → UCS2).

---

## 9. Access-control model

Authorization is a bitmask (`access.h`) with a numeric ordering used for `>=` checks:

| Level | Value | Typical use |
|-------|-------|-------------|
| `ACCESS_NONE` | `BIT(0)` = 1 | unauthenticated |
| `ACCESS_USER` | `BIT(1)` = 2 | normal user commands |
| `ACCESS_ADMIN` | `BIT(2)` = 4 | configuration writes, reboot |
| `ACCESS_SYSTEM` | `BIT(3)` = 8 | system/debug commands |

- Command authorization is checked against each table row's `min_auth`.
- Config authorization is checked per item in `cfg_table.c`
  (`cfg_table_access_read` / `cfg_table_access_write`).
- Session authorization is carried in `access_t { auth, time, source, channel }`.
  `channel` is declared but never written (dead field).

---

## 10. Suggested follow-ups

1. Decide on and document the intended trust model for the UART service port
   (§8) — is pre-authorized `ACCESS_SYSTEM` intended, and for how long?
2. Add a phone-number check (or explicit allow-list) to the SMS command path.
3. Widen host-test coverage: `net.c` UDP routing, `cfg.c` access gating, `net/udp.c`,
   and the modem URC paths are untested on the host.
4. Update `tests/README.md` ("Modules under test") and remove the stale
   "bug discovery / fail by design" comment in `tests/test_pdu.c`.
