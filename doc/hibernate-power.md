# Hibernate power consumption

Hibernate is the repeating ON/OFF duty cycle: awake for the ON time, then in
a low-power OFF period, woken by the RTC wakeup timer or by activity on
USART1_RX.

Measured on the unit at 12 V input:

| state | current |
|---|---|
| normal run, modem active, GNSS suspended | ~15 mA |
| same, addon module suspended with `SUSPEND` | ~9 mA |
| hibernate OFF period, Shutdown mode + modem fix | ~5 mA |
| **hibernate OFF period, Stop mode (current)** | **0.4 mA at 12 V, 0.6 mA from a 3.4 V battery** |

## Current low-power mode: Stop 1

The OFF period is Stop 1 mode (`PWR_CR1.LPMS = 001`), not Shutdown:

- CPU stops, SRAM and register contents are retained, execution continues
  after the wakeup at the instruction after `WFI` — no reset, no bootloader
  pass, no backup-domain state needed for the running cycle.
- The voltage regulator runs from the low-power regulator (main regulator
  off). STM32G473 datasheet (VDD 3.0 V, RTC on the 32.768 kHz LSE crystal):
  Stop 1 + RTC is ~85 µA typ at 25 °C (220 µA at 55 °C, 660 µA at 85 °C),
  vs 0.565 µA for Shutdown + RTC. The wakeup latency is ~10 µs to run mode
  instead of a ~270 µs reset plus a full boot.
- GPIO configuration and output levels are kept during Stop, so all
  powered-down pin states are simply held by the output drivers: the
  battery switch (PA3, see below), GNSS_ON, EXT PWRC/RST, CAN_SHDN,
  LTE_OE, battery charge/test. No PWR pull workaround is needed in Stop.

The STOPWUCK/HSI16 rule applies: after a Stop wakeup the hardware runs on
HSI16 with the PLL disabled, so `sys_clock_restore()` re-arms the 48 MHz PLL
and the peripheral clock sources before the application resumes.

## What the OFF loop does

```
modem off (modem_main_power_off, confirmed AT+QPOWD)
wakeup timer = 1 s periodic ticks (RTC_WKUP_IRQn) + USART1_RX EXTI line 5
suspend scheduler, power down GPIOs, disable ADC, stop charge/test
loop:
    wd_feed()
    lpm_stop()                    # Stop 1, WFI
    wake flags: UART -> leave OFF, RTC -> ++elapsed
    until elapsed >= off_min * 60 s
restore 48 MHz clock, power state, GNSS power if it was on, EXT UART, ADC
request modem NET_OK; ON period starts (deadline from the wake time)
```

- **1 s RTC ticks feed the hardware watchdog.** The IWDG is started at boot
  (LSI/256, RLR 300, ~2.4 s typical) and its FLASH_OPTR production bit
  `IWDG_STOP` is 1 (counter keeps running in Stop). Without feeding, the
  IWDG would reset the unit ~2.4 s into the OFF period. Each 1 s tick wakes
  the CPU briefly, `wd_feed()` reloads the IWDG and the loop suspends
  again. A stalled wakeup (RTC not firing) therefore still ends in a
  watchdog reset instead of a dead unit.
- The RTC_WKUP_IRQHandler enables backup-domain access (`PWR_CR1.DBP`)
  around the `WUTF` clear — without it the clear is ignored and the
  interrupt stays asserted.
- **USART1_RX (PC5) ends the OFF period early.** In Stop the line is PC5 /
  EXTI line 5 falling edge with a GPIO pull-up (WKUP5 is a
  Standby/Shutdown function, not used in Stop). The byte that generates the
  edge is lost while the CPU wakes; the host must repeat it (e.g. `VER`
  sent during OFF produced the reply after the wake).
- ADC: the ADC left enabled would keep drawing in Stop; `adc_suspend()`
  stops conversion, disables the ADC and internal regulator and puts it in
  deep power-down. `adc_resume()` reinitializes it (calibration polled,
  no scheduler dependency) — with the sleep current down at 0.4 mA the ADC
  supply would be a noticeable share without this.
- Battery charge and battery test are forced off for the OFF period and
  restored after wake (`power_suspend()`/`power_resume()`).

## What is still powered in Stop

Everything with a permanent supply remains connected; only the firmware
controlled enables are off:

- **Modem BG95 (MOD2)** on `V_LTE`: powered off by `AT+QPOWD=1` before
  Stop; wake re-runs `PWRKEY` and the modem state machine (`NET OK` ~9 s).
  This was the original 5 mA: `_hw_off()` used a nolock AT path whose
  wakeup was commented out while the task kept the module asleep, so the
  power-down command was lost. `modem_main_power_off()` now takes the AT
  lock, sends the command and only reports success when the module
  confirms.
- **Addon BLE module** on J3.9 (VCC through L9, never switched):
  `SUSPEND` stops its radios and parks UART4 TX high (pull-up), which keeps
  it asleep.
- **GNSS LC86L** on `GNSS_VCC` via IC4 (TPS22917, enabled by PB4): held off
  by driving GNSS_ON low. In Stop the pin keeps its driven level, so the
  missing external pull-down on PB4 no longer lets the receiver float on.
- **Battery switch** PA3 (BAT_ENA, active high → Q3 → Q2 → cell to V_LTE):
  held by its driven output level. When the cell is connected it stays
  connected through the OFF period and serves as backup when the 12 V
  supply drops; when `power.c` disconnected an empty cell, PA3 stays low.
- **W25Q128 flash and LIS2DH12 accelerometer** remain on VCC; their chip
  selects keep the driven state in Stop (no floating selects as there were
  in Shutdown).
- **Converter / LDO quiescent** (IC1 LMR38020 ~70 µA on the 3.9 V rail,
  IC2 TPS7A0533 ~1 µA) and the MCU Stop 1 + RTC (~85 µA class at 25 °C at
  VCC, plus the 1 s wake duty) form the remaining baseline of the 0.4 mA at
  12 V / 0.6 mA at 3.4 V.

## Power tree (for reference)

```
V+ (12 V input) ── IC1 LMR38020 buck ── V_HSW (siren rail, IC11)
V4 (battery / backup) ── IC3 LM66100 ideal diode ── V_LTE ── MOD2 BG95 (always)
                                              └────── IC2 TPS7A0533 ── VCC (3.3 V)
VCC ── IC4 TPS22917 load switch ── GNSS_VCC ── MOD1 LC86L
VCC ── IC10/IC9 TXB0304 level shifters ── modem UART (enabled by LTE_OE)
VCC ── L9 ── J3.9 (addon module supply, always on)
```

Nets from the netlist in `doc/jca-123.net`: `V_LTE` (MOD2 pins
32/33/52/53), `VCC` (IC5, IC6, IC7, IC12, IC4 IN, level shifters),
`GNSS_ON` → IC4.3, `/main/GNSS_VCC` (MOD1.4), `CAN_SHDN` → RN3 → IC12.5/8.

## History: the Shutdown era

Hibernate originally used Shutdown mode. The investigation that track is
described here briefly; it explains why some hardware notes remain:

- On entering Shutdown the GPIO configuration is lost; only `PWR_PUCRx/PDCRx`
  pulls with `PWR_CR3.APC` set survive. Every pin whose "off" state came
  from a driven level floated for the whole OFF period.
- Findings and fixes kept from that phase:
  - `CAN_SHDN` was driven low (transceiver enabled); changed to high
    (`can_init()` shutdown state).
  - PA3 (battery switch) floated and Q3/Q2 dropped the cell exactly when
    the backup was needed; it was held by a PWR pull following
    `power_bat_connected()` (R19 on `PWR_BAT_ON` is DNP).
  - `FLASH_CS`/`ACCL_CS` floated; PB4 (GNSS_ON) has no PWR pull-down at all
    (a board-level pull-down would have been needed). Neither matters in
    Stop because GPIO levels are retained.
  - The modem power-down fix above reduced Shutdown sleep current from
    ~12 mA to ~5 mA; the switch to Stop mode brought it to 0.4 mA, and the
    remaining Shutdown suspects (floating GNSS enable, always-powered addon
    module supply on L9) no longer apply to the stopped MCU's pins.

## Notes and caveats

- The ON period deadline is computed from the Stop wake time; while the
  scheduler is suspended in Stop the FreeRTOS tick (`os_timer`) does not
  advance (the hardware timer counts the OFF period in 1 s ticks instead).
- A reset during the OFF period (watchdog fault, brown-out) is still
  recoverable: the active cycle and the OFF/ON minutes live in backup
  words (`BKP14`/`BKP15`) so a rebooted unit resumes the cycle after the
  ON time expires.
- The STM32G473's IWDG option bit `IWDG_STOP` is 1 in the ST production
  value; the 1 s feed loop relies on the IWDG running in Stop. If a build
  changes that option bit, the feed loop still works but the watchdog
  would no longer catch a failed tick wake.
- The 12 V figure includes IC1's quiescent draw; from the 3.4 V battery the
  measured current is 0.6 mA, consistent with the 3.3 V rail load plus the
  LDO.
