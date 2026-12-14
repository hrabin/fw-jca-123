# Hibernate power consumption — analysis

Measured on the unit at 12 V input:

| state | current |
|---|---|
| normal run, modem active, GNSS suspended | ~15 mA |
| same, addon module suspended with `SUSPEND` | ~9 mA |
| hibernate (MCU in Shutdown, OFF period), before the modem fix | ~12 mA |
| hibernate after the modem fix | **~5 mA, stable** |

The 10 mA peaks disappearing with the modem fix confirms that they were the
registered module's paging; what is left is a steady load, not a radio.

The MCU itself is not the problem: in Shutdown the STM32G473 draws microamps
and the voltage regulator is disabled. 12 mA at 12 V is ~144 mW of *external*
load, so something on the board is still switched on during the OFF period.

The netlist used below is in `doc/jca-123.net`
(`kicad-cli sch export netlist --format kicadsexpr`).

## Power tree

```
V+ (12 V input) ── IC1 LMR38020 buck ── V_HSW (siren rail, IC11)
V4 (battery / backup) ── IC3 LM66100 ideal diode ── V_LTE ── MOD2 BG95 (always)
                                              └────── IC2 TPS7A0533 ── VCC (3.3 V)
VCC ── IC4 TPS22917 load switch ── GNSS_VCC ── MOD1 LC86L
VCC ── IC10/IC9 TXB0304 level shifters ── modem UART (enabled by LTE_OE)
VCC ── L9 ── J3.9 (addon module supply, always on)
```

Nets from the netlist: `V_LTE` (MOD2 pins 32/33/52/53), `VCC` (IC5, IC6, IC7,
IC12, IC4 IN, level shifters), `GNSS_ON` → IC4.3 (TPS22917 ON),
`/main/GNSS_VCC` (MOD1.4), `CAN_SHDN` → RN3 → IC12.5/8.

Two things follow: the modem and the addon module are **always powered** (no
load switch), and the only loads firmware can really switch off are GNSS
(via IC4), the charger/battery test, the siren/lock drivers, CAN and the
level shifters.

## What Shutdown changes

On entering Shutdown the GPIO configuration is lost; the HAL states that the
I/Os are then "either with a pull-up or pull-down or kept in analog state".
Only the `PWR_PUCRx/PDCRx` configuration survives, and only with
`PWR_CR3.APC` set. Every "off" state that was created by driving a pin is
therefore lost unless a pull holds it: the pin floats for the whole OFF
period.

## What the remaining 5 mA is not: IC1

IC1 (LMR38020) is the main supply: `V+` (12 V) -> IC1 -> `VCC_3V9_1` (3.9 V)
-> L3 -> `V4` -> IC3 ideal diode -> `V_LTE` -> IC2 LDO -> `VCC` (3.3 V). Its
EN pin is tied to `V+`, so it is always enabled, also during the sleep — but
its own draw cannot explain 5 mA:

- feedback divider R1 (2M2) || R2 (100k) over R6 (33k) = 95.7k / 33k; with the
  1.0 V reference that gives exactly 3.90 V, matching the net name
  `VCC_3V9_1`. Divider current: **30 µA** at 3.9 V.
- converter quiescent current: ~40 µA class (check the LMR38020 datasheet for
  the exact value used in PFM at light load).

Together that is ~70 µA on the 3.9 V rail, i.e. **~0.2 mA at 12 V** worst case
— about 4 % of the measured 5 mA.

5 mA at 12 V is 60 mW, which is ~15 mA at 3.9 V. So a real load sits behind
IC1, on the 3.9 V / 3.3 V rails. At light load a buck in PFM either delivers
that load (input current scales with it) or, if it were the converter itself,
the current would not scale with the 3.9 V rail at all — lifting L3 separates
the two cases cleanly.

## Confirmed cause: the modem never powered down

`modem/modem_main.c: _hw_off()` sent `AT+QPOWD=1` with
`modem_at_ok_cmd_nolock()`, and the wakeup call in that path is commented out
(`modem_at.c:92`). `modem_main_task()` puts the modem to sleep after every
pass (DTR high, `AT+QSCLK=1`), so the power-down command was written into a
sleeping module, which ignores RX data. The 10 s AT timeout expired, the code
retried and then switched the level shifters and the UART clock off anyway.

The log proved it before the fix:

```
 91045 W(HIB): OFF for 10 min
102145 W(HIB): OFF for 10 min      <- 11.1 s later = 10 s timeout + 1 s retry
102145 D1(HIB): SUSPEND
```

The modem stayed registered for the whole OFF period. A registered
NB-IoT/LTE module in DRX draws a few mA with periodic paging bursts — which
is exactly the 5 mA with peaks above 10 mA that was measured. It also means
`MODEM_MAIN_STATE_OFF` was a lie: it reported "off" without confirmation, and
hibernate trusted it.

Fix: `modem_main_power_off()` takes the AT lock (which drives DTR low and
waits before sending), sends `AT+QPOWD=1`, waits for `OK`, and only then cuts
the level shifters and reports the result. Hibernate retries once on a failure
and logs `modem stayed on` instead of pretending.

After the fix, on the unit:

```
 79.7 W(HIB): OFF for 10 min
 79.8 D1(HIB): SUSPEND            <- 0.1 s, first attempt confirmed
...
256.3 W(HIB): resume, ON 1 min, OFF 10 min
262.6 D1(MM): PWRKEY               <- !AT failed, so the modem really was off
271.5 I(MM): NET OK
317.6 W(HIB): OFF for 10 min
317.7 D1(HIB): SUSPEND             <- second cycle, again first attempt
```

The `PWRKEY` line is the evidence: before the fix a resume would have found
the modem alive and skipped the power key.

## Remaining suspects

### 1. GNSS switch can float on — check TP16, no firmware fix possible

`GNSS_ON` (PB4) drives IC4.3, the ON input of the TPS22917 load switch.
The net has exactly two nodes (MCU, switch) and **no pull resistor**. In
Shutdown PB4 floats, so the switch enable is undefined and input leakage can
take it high, which powers the LC86L (~25 mA at 3.3 V, i.e. roughly 7 mA at
12 V). That alone would explain most of the 12 mA, and it also explains why
hibernate is close to the 15 mA run figure — the GNSS receiver would be back
on while only the MCU is off.

Worse, firmware cannot hold it: on port B the PWR pull-down registers exist
for PB0..PB3 and PB5..PB15 — **PB4 has only a pull-up**. So this needs a
hardware change: 100 kΩ from PB4 (or IC4 pin 3) to GND.

The LC86L draws ~25 mA at 3.3 V when tracking (~7 mA at 12 V), so a GNSS that
was switched on again would account for most of a 5 mA reading; it is also the
reason the sleep current is not reproducible — the floating enable decides per
power cycle.

### 2. CAN transceiver was driven into normal mode (fixed)

`can_init()` drives `HW_CAN_SHDN` **high** as the shutdown state, but
`_power_down()` set it **low** — the opposite, i.e. the MAX33040 was enabled
right before sleeping, on a terminated bus. Changed to `HW_CAN_SHDN_HI`, and
the pin is now held high by the PWR pull-up.

### 3. Addon module is still powered

J3.9 is fed from VCC through L9, so `SUSPEND` puts the module to sleep but
does not remove its supply. Its own reply says "radios off; activity on the
wired uart wakes and restarts it", so any activity on UART4 TX wakes it again.
The line is parked high with a PWR pull-up (weak, tens of kΩ); if the module's
RX is pulled down (or has a low input threshold), the weak pull may not hold
it, the module sees activity and restarts. A 10 kΩ pull-up on the module RX
would make it robust.

Also unresolved: `HW_BLE_PWRC` polarity. `ble_init()` and `ble_cmd()` show
the module answers while PWRC is low, so high is treated as "disabled" now;
if that is wrong it keeps the module enabled through the sleep.

### 4. Converter quiescent (standing baseline)

IC1 and IC2 keep their quiescent current with no load: ~70 µA on the 3.9 V rail
for IC1 (see above), ~1 µA for the TPS7A0533. That is the floor for a good
measurement — well under 1 mA.

## Measurement plan

With a meter on the 12 V feed, during the OFF window only (not averaged over
the ON period):

1. **Split IC1 from the board:** lift one side of L3 (the ferrite between
   `VCC_3V9_1` and `V4`). If the input current falls to <1 mA, IC1 is innocent
   and the load is downstream. If it stays at 5 mA, the converter itself is the
   load and the LMR38020 needs a closer look (part marking, PFM behaviour).
2. **GNSS:** `GNSS_VCC` at TP16. 0 V = off. ~3.3 V = the receiver is running;
   then tie PB4 to GND (10 kΩ) and re-measure — the drop is the GNSS share,
   and the permanent fix is that pulldown.
3. **Addon module:** lift L9 (its supply from VCC) and re-measure. Also worth
   checking whether the module is really asleep: `SUSPEND` stops its radios,
   its supply is not switched.
4. **Small stuff** (µA, not the 5 mA): `FLASH_CS` and `ACCL_CS` have no
   pull-ups either, so both chips see a floating select in Shutdown.

## Firmware changes (not committed)

- `sdk/drv_g4/lpm.{c,h}`: `lpm_pull_set(port, pin, pull)` and
  `lpm_pull_clear_all()`. A pin cannot have both pulls; the first pull set
  enables `PWR_CR3.APC`.
- `sdk/drv_g4/uart.c`: `uart4_sleep()` now uses `lpm_pull_set()` instead of
  its own register writes.
- `app/hibernate.c`: `CAN_SHDN` high (see 2), and before Shutdown the pins
  that must not float are held: PB12 (LTE_OE) down, PB14 (CAN_SHDN) up,
  PC0 (battery charge) down, PA4 (battery test) down, PC9 (module PWRC) up,
  PC8 (module reset) down. PB4 is missing on purpose — see 1.
- `app/hibernate.c` + `app/power.{c,h}`: the battery switch PA3 (BAT_ENA) is
  held in the state the power task chose — pull-up while the cell is
  connected (`power_bat_connected()`), pull-down while it is out. Without
  that the pin floated in Shutdown and Q3/Q2 dropped the cell for the whole
  OFF period, so the backup was never available when the main supply failed.
  R19 on `PWR_BAT_ON` is DNP, hence firmware is the only hold.
- `modem/modem_main.c`: `_hw_off()` and the new `modem_main_power_off()` wake
  the modem before `AT+QPOWD` and report the result; hibernate uses the latter.

What is still missing is the GNSS enable hold, and that one is a board change.
