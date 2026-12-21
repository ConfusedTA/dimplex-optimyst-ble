# Dimplex Opti-myst over BLE → Home Assistant

Full Home Assistant control of a Bluetooth-remote **Dimplex Opti-myst** electric fire
(advertised as `FI2403<Dimplex>`, this unit believed to be an **RTOPW20E**, possibly sold
as the **"Tahoe"**) — flame/mist effect, flame level, heater and setpoint, plus water and
temperature sensors — from a single ESP32 running **ESPHome**, with no cloud. You need the
original remote **once**, to recover the pairing passkey (see below); after that it's
redundant for day-to-day control.

<p align="center">
  <img src="docs/fire-in-situ.png" alt="Wall-mounted black-glass Dimplex Opti-myst fire (FI2403&lt;Dimplex&gt;)" width="420">
  <br>
  <em>The fire this was developed on — a wall-mounted black-glass Opti-myst.</em>
</p>

It also documents **how to recover the fire's per-unit BLE passkey using only an ESP32**
(no Bluetooth sniffer hardware), which is the part that makes the rest possible.

> These Opti-myst fires pair with their remote using BLE **LE legacy pairing with passkey
> entry**, and the passkey is unique per unit. Without it you cannot talk to the fire.

## Which Dimplex BLE project do I need?

Dimplex has shipped several different Bluetooth fire generations, each with its own protocol.
Make sure you're in the right place:

| Your fire | Pairing | Project |
| --- | --- | --- |
| **Opti-myst, BLE remote, advertises `FI2403<Dimplex>`** (e.g. RTOPW20E) | LE **legacy passkey**, no bonding — passkey **recoverable with just an ESP32** (this repo) | **← you are here** |
| Opti-myst **Cassette 400** (CAS400) | legacy passkey, recovered with an nRF52840 sniffer | [Lammerink/Dimplex-Optimyst-BLE](https://github.com/Lammerink/Dimplex-Optimyst-BLE) (Arduino + MQTT) |
| **Flame Connect** app fires (e.g. Vivente VVT75-EU) | MITM **bonding** with the 6-digit PIN you already have from the app | [zjeeraar/flame-connect-home-assistant](https://github.com/zjeeraar/flame-connect-home-assistant) (ESPHome) |

If your fire is controlled by the **Flame Connect phone app**, you want zjeeraar's project, not
this one — the register map and pairing differ. This repo is specifically for the older
BLE-**remote** Opti-myst fires, where the hard part is that there's no app to read the PIN from,
so the passkey has to be recovered from the remote.

## What's here

| Path | What it is |
| --- | --- |
| [`esphome/lounge.example.yaml`](esphome/lounge.example.yaml) | The finished ESPHome bridge: effect switch, flame level, heater + setpoint, water/temperature sensors, optional DHT22 room sensor. **Start here if you already have your passkey.** |
| [`esphome/secrets.example.yaml`](esphome/secrets.example.yaml) | Template for your ESPHome `secrets.yaml`. |
| [`fake-fire/`](fake-fire/) | ESP32 sketch that impersonates the fire so the remote pairs with *it* — used to capture the pairing exchange. |
| [`dump-tool/`](dump-tool/) | ESP32/NimBLE client that pairs with the real fire and dumps every readable register. Used to map what each remote button changes. |
| [`crack_legacy.py`](crack_legacy.py) | Brute-forces the 6-digit passkey offline from one captured pairing exchange (seconds). |
| [`nimble-smp-logging.patch`](nimble-smp-logging.patch) | Patches NimBLE-Arduino 2.3.9 to print every raw SMP PDU, so the pairing values can be captured. |
| [`register-dump-effect-off.log`](register-dump-effect-off.log) / [`-on.log`](register-dump-effect-on.log) | Example register dumps with the effect off vs on. |

## How to recover the passkey (ESP32 only, no sniffer)

In LE legacy passkey pairing the initiator (the remote) sends its **confirm** value *and then
its **random** value* before it verifies the other side. So a fake fire can collect both,
deliberately fail the pairing (nothing gets bonded), and the 6-digit passkey is then
brute-forced offline — only 1,000,000 candidates.

1. **Build `dump-tool/`** (PlatformIO). Apply [`nimble-smp-logging.patch`](nimble-smp-logging.patch)
   to the project-local NimBLE copy at
   `.pio/libdeps/esp32dev/NimBLE-Arduino/src/nimble/nimble/host/src/` so it prints
   `[SMP RX]` / `[SMP TX]` lines. Flash it, let it scan for `*Dimplex*`, and note your fire's
   advertised name and address.
2. **Build and flash `fake-fire/`.** Edit `FIRE_ADDR` to your fire's address (the sketch sets
   the ESP32's base MAC to that address − 2 so it advertises from the fire's address). It
   copies the fire's advertisement, scan response and Pairing Response
   (`02 00 00 04 10 00 00` = DisplayOnly / MITM / no bond / no SC).
3. **Switch the real fire OFF.** Insert the remote's batteries (or press ENTER). The remote
   connects to the ESP32 and starts pairing. From the serial log, collect the raw PDUs:
   `preq` (`01…`), `pres` (`02…`), `Mconfirm` (`03…`), `Mrand` (`04…`), and the remote's address.
4. **Crack it** (needs Python + `cryptography`):
   ```bash
   pip install cryptography
   python crack_legacy.py \
     --preq <01..> --pres <02..> --mconf <03..> --mrand <04..> \
     --ia <remote-addr> --iat 0 --ra <fire-addr> --rat 0
   ```
   It self-tests against the Bluetooth Core spec vector, then prints `PASSKEY FOUND: nnnnnn`.

Put that passkey into `esphome/lounge.example.yaml` (`fire_passkey`) and flash the bridge.

## Build notes

- PlatformIO, platform `pioarduino` 55.03.313 (Arduino-ESP32 3.3.13), `h2zero/NimBLE-Arduino@2.3.9`.
- Build in an **isolated** `PLATFORMIO_CORE_DIR` with a **short path** (Windows path-length limits).
- The ESPHome bridge needs `CONFIG_BT_GATTC_MAX_CACHE_CHAR: "100"` — the fire has 54
  characteristics and Bluedroid's default GATT cache silently drops the ones past its limit
  (including `0x4008`, the main status register).

## Register map (verified on this unit)

All registers are in **one service, 16-bit UUID `0x0000`**, 48 characteristics (54 total).
**None notify — poll them.** Resolve by UUID, not by handle (handle layout differs between models).

| UUID | Meaning |
| --- | --- |
| `0x4008` | Main status: **`01` = effect on, `00` = off** (the `06` from Engine 56 docs is rejected with a beep on this unit) |
| `0x4009` | Flame level, `1`–`6` |
| `0x4003` | Mist-maker load: `01` + LE16, ~930–990 with water, ~3 when dry (low-water detection) |
| `0x4004` | Effect intensity %, 2nd byte |
| `0x0008` | Internal temperature: `01`, degrees, tenths |
| `0x1001` | Heater: byte0 **`02` = on, `04` = off** (write 2 bytes) |
| `0x1003` | Setpoint, LE16 °C (write `[deg,00]`, only while the heater is on; reads `7` when off; the fire resets it to 21 on each heater-on; limits 15–32 from `0x1006`) |
| `0x0003` | byte1 = `01` while the heating element is actually on (the thermostat cycles it) |
| `0x4012` | reads `02` (heater power level, not fully mapped) |

Notes on behaviour:
- The fire holds **one BLE connection at a time** — while the ESP32 is connected the remote can't connect, and vice-versa (the config exposes a "Fire BLE Link" switch to release it).
- The rocker switch underneath is mains power; on power-up the fire starts the effect by itself.
- The heater's own thermostat throttles hard near setpoint (ran ~60 s then idled minutes at a ~2 °C gap; ran continuously at setpoint 30). To force heat, set a high setpoint.

## This unit's values (worked example — change them for yours)

These are the concrete values from the fire this was developed on. **Yours will differ** — the
passkey especially is unique per unit.

- Passkey: **695737**
- Remote address: `00:a0:50:26:46:a0`
- Fire address: swaps between `00:a0:50:c6:24:a3` and `80:49:29:19:95:80` across power cycles
- Advertisement: name `FI2403<Dimplex>`; scan-response manufacturer data `ECOoptimyst01`

## Safety and scope

- This controls a **mains electric heater**. Use at your own risk; verify the register map on
  your own unit with `dump-tool/` before trusting the heater controls — other Opti-myst models
  may map registers differently.
- The passkey recovery here works only against **your own fire**, using **its own remote**. It
  is for interoperability with hardware you own.

## Credits

Register meanings cross-referenced with
[JeroenLind/Dimplex-Control](https://github.com/JeroenLind/Dimplex-Control) and
[Lammerink's dimplex-optimyst-ble work](https://github.com/Lammerink). The passkey-recovery-without-a-sniffer
method and the ESPHome bridge here are this project's contribution.

Licensed under the [MIT License](LICENSE).
