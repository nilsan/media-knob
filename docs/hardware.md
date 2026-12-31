# Hardware: Guition JC3636F118 pin map

The board is the **Guition JC3636F118** ("S31CNC knob core board v1", ESP32-S31NRV16,
16 MB flash, 16 MB octal PSRAM). The factory app is `PROJECT_N7_IDF`.

## Sources

| tag | source |
|-----|--------|
| **SCH** | Vendor schematic PDFs (`JC3636F118_GPIO.pdf`, `_S31.pdf`, `_OTHER.pdf`, `_DAC&LCD.pdf`, `_P.pdf`), net lists read with `pdftotext` |
| **VND** | Vendor ESP-IDF 6.1 demo `main/device/pinconfig.h`, and the xiaozhi board `boards/guition-jc3636f118/config.h` |
| **LOG** | Serial boot log of the factory firmware (`/dev/ttyACM0`, 115200) |
| **FW**  | Static analysis of the factory app image (app0) |
| **HW**  | Observed on the device running a test ESPHome firmware |

Vendor package: `JC3636F118_knob_EN.zip` from the Guition download server (`pan.jczn1688.com`, link in
the CNX Software article of 2026-10-22). It holds schematics, ESP-IDF 6.1.0 demos, an Arduino demo and the panel INI.
A local copy is not kept in this repo.

Confidence levels: **verified** = seen working on this unit; **strong** = schematic and vendor code agree,
or the factory log confirms them, but not exercised by our firmware; **guess** = inferred from partial evidence.

## Pin table

| Function | GPIO | Evidence | Confidence |
|----------|------|----------|------------|
| I2C0 SDA (touch + haptic) | 11 | SCH (TP_SDA = HAPTIC_SDA), VND | **verified** (I²C bus scan: 0x15, 0x5A) |
| I2C0 SCL (touch + haptic) | 10 | SCH, VND; 2.2 kΩ pull-ups R16/R17 | **verified** (I²C bus scan: 0x15, 0x5A) |
| CST816 touch @0x15 | (I2C0) | LOG `Bus 0 found device at 0x15`, `CST816: IC id: 182` | **verified** (I²C bus scan: 0x15, 0x5A) |
| Touch INT | 8 | SCH, VND | strong (CST816D chip id read after reset; no touch event seen, nobody at the device) |
| Touch RST | 9 | SCH, VND | strong (CST816D chip id read after reset; no touch event seen, nobody at the device) |
| DRV2605L haptic @0x5A | (I2C0) | LOG `found device at 0x5A`, SCH U13 | **verified** (I²C bus scan: 0x15, 0x5A) |
| DRV2605 EN | tied to 3V3 | SCH: HAPTIC_EN net = pull-up rail | strong |
| DRV2605 IN/TRIG | tied to GND | SCH: HAPTIC_TRIG net = encoder common / GND | strong |
| LCD QSPI CLK | 12 | SCH, VND | strong (init runs without error; not visually verified) |
| LCD QSPI CS | 13 | SCH, VND | strong (init runs without error; not visually verified) |
| LCD QSPI D0..D3 | 14, 15, 16, 17 | SCH, VND | strong (init runs without error; not visually verified) |
| LCD RST (active low) | 18 | SCH, VND | strong (init runs without error; not visually verified) |
| LCD TE | 19 | LOG `GPIO TE sync enabled on GPIO19`, SCH, VND | strong (not used by ESPHome) |
| LCD backlight (PWM, active high, N-FET Q1) | 5 | SCH, VND (LEDC 20 kHz, 10 bit) | strong (LEDC configured; brightness not observed) |
| Rotary encoder A (EC1_B net) | 6 | SCH, VND `GPIO_KNOB_A` | strong (pins idle high; rotation not tested, direction unverified) |
| Rotary encoder B (EC1_A net) | 7 | SCH, VND `GPIO_KNOB_B`; 10 kΩ pull-ups R59/R60 | strong (pins idle high; rotation not tested, direction unverified) |
| Knob push button | none | SCH: encoder has A/B/common only | strong |
| BOOT key (active low, strapping) | 61 | SCH: BOOTMODE = GPIO61, R19 10k pull-up | strong (idle reads released; press not tested) |
| I2S DAC BCK (PCM5100A) | 53 | SCH, VND | strong |
| I2S DAC LRCK/WS | 51 | SCH, VND | strong |
| I2S DAC DIN (ESP DOUT) | 52 | SCH, VND | strong |
| I2S MCLK | none | SCH (PCM5100A SCK tied off, PLL from BCK), VND `MCLK NC` | strong |
| DAC XSMT (high = unmuted) | 50 | SCH (XSMT, R5 100k), VND `PIN_PA_CTRL` set 1 | strong |
| PDM mic CLK (MSM261D4030H1CPM) | 39 | SCH, VND; HW: PDM capture gives quiet-room samples (±30 after settling) | **verified** (data flows; not acoustically tested) |
| PDM mic DATA | 37 (strapping pin) | SCH, VND, HW as above | **verified** (data flows) |
| Battery / supply ADC | 55 (ADC2 ch5) | SCH (10k/15k divider on BATT_ADC), FW constants 10000.0/15000.0, HW raw readings: ×1.667 | strong inference (reads 5.44 V on USB, see below) |
| Buzzer (N-FET Q2) | 44 | SCH (`BUZZER` net); population unknown | guess |
| SDMMC CLK / CMD | 24 / 25 | SCH, VND; LOG `TF Card : SDSC 480MB`; HW: identified over CMD/CLK | **verified**: a 480 MB SD chip ("APPSD", made 2026-04) is inside, always powered; the case has no card opening |
| SDMMC D0..D3 | 20, 21, 22, 23 | SCH, VND | strong |
| IMU QMI8658 I2C SDA / SCL | 42 / 43 | SCH: footprint "shipment without installation"; LOG bus 1 scan empty; HW: GPIO42 ADC reads 0, so the 2.2k pull-ups are not fitted either | **verified** not populated |
| USB D-/D+ | native USB-Serial/JTAG | SCH, HW (flash + log over /dev/ttyACM0) | **verified** |
| Console UART0 TX/RX | 59 / 58 | LOG `GPIO 59 and 58 are used as console UART` | verified (log) |
| Free / NC | 2, 3, 4, 54 ("54 works poorly" note in SCH) | SCH | strong |

Notes:

- GPIO26..28, 30..32 are SPI flash pins on the S31 (ESPHome refuses them). The older
  `pinconfig.h` variant lists `PIN_RGB_DATA GPIO26`; there is no LED ring on this board.
- Encoder direction depends on the A/B order. VND uses A=6/B=7; the schematic net names are swapped (EC1_A=7).
- Power: TP4055 charger, side switch (left = on) selects battery vs. off; with USB plugged in the "5V" rail is VBUS through a diode.
  The ADC on GPIO55 therefore reads the system rail: about VBAT on battery, about 4.6-5 V on USB. There is no charge-status GPIO.
- The USB-C port is orientation-sensitive (vendor, and **verified**): one orientation is the ESP32 native USB, the other goes to a pass-through (USB_DP2/DN2). Flipped, the knob still gets power and charges, but the computer sees no USB device. A charge-only cable gives the same symptom.


## Battery ADC

- The S31 ADC has one attenuation (0 dB) and IDF 6.1 has **no calibration scheme** for it, so ESPHome logs
  "readings are uncalibrated" and scales raw values as `raw × 3.3 / 4095`.
- Divider: the factory app has the float constants `10000.0, 15000.0` next to each other (adc_battery_estimation
  upper/lower resistor). Raw readings: GPIO55 = 4049 on USB power. GPIO44 with the internal pull-up against its
  100k pull-down = 2185 (≈1.76 V if full scale is 3.3 V, which implies a plausible ~87k pull-up; a 2.0 V full scale would
  need ~210k). With ~3.3 V full scale, ×2.5 would give an impossible 8.1 V rail; ×1.667 gives 5.44 V on USB. So
  `board.yaml` first used `multiply: 1.6667` (10k upper / 15k lower; now a fitted scale, see design.md "Battery"). The schematic text reads as R6 15k on top. The
  labels don't match the BOM, and the firmware plus measurement win.
- On USB the reading sits near ADC saturation (5.4-5.5 V). On battery (3.0-4.2 V) the pin sees 1.8-2.5 V, well in
  range. Not yet checked on battery. Calibrate against a multimeter if accuracy matters.
- No charge-status GPIO exists (TP4055 CHRG is not routed to the ESP).

### From Guition's schematics (2026-12-12)

Guition's download package for the board (`JC3636F118_knob_EN.zip`, folder `6-Schematic diagram`) has the
schematics; they correct parts of the inference above:

- Divider: R6 15k from the "5V" rail to BATT_ADC (GPIO55), R63 10k to GND, no capacitor: the pin sees 0.4 x
  the rail (x2.5). It measures the system rail, not the cell.
- Power path: TP4055 charger (U6, R_PROG 1.6k, about 625 mA), its CHRG pin tied to GND (no charge LED, no
  status signal anywhere). VBUS reaches the rail through a DSK34 Schottky; a P-FET (SI2301, gate on VBUS)
  disconnects the cell while USB is present, so on USB the rail is VBUS minus the diode (~4.6-4.7 V) and the
  ADC cannot see the cell or the charge state. The side switch cuts the rail after this (charging continues
  when switched off).
- No battery protection IC on the board (any protection is in the cell pack). Connector MX1.25.
- 3.3 V comes from a TLV62569 buck converter on the rail. Below about 3.35-3.4 V cell it runs at 100 % duty and
  3.3 V follows the cell down until the ESP32 browns out.
- The S31 ADC (0 dB only, no eFuse calibration used) behaves as zero at mid-scale: with ESPHome's raw x 3.3/4095,
  raw ~= 2048 + 1087 x V(pin). One point (full cell 4.17 V = raw 3862) fixes the gain; the model then puts the
  repeatable minimum of the reading before shutdown (raw ~3491) at a 3.32 V rail, the buck's dropout, and USB at
  4.59 V. `board.yaml` implements this line (x1.34, then calibrate_linear 3.81 -> 3.40, 4.17 -> 4.17).
  Refit with a multimeter and the "Battery ADC Raw" sensor.

## LCD

- Panel: ST77916, 360×360 round, RGB565, QSPI (SPI2 host), colour inversion on (factory sends `0x21` INVON), RGB order.
- Factory init table (found in app0 at file offset 0x444b4, 185 entries of `st77916_lcd_init_cmd_t`) is
  **byte-identical** to ESPHome's `mipi_spi` model `ESP-VOCAT` built-in sequence (181 panel commands), plus the
  standard `21 11(120 ms) 35 29` tail (INVON, SLPOUT, TEON, DISPON). Zero-valued data literals sit in .bss, so their
  pointers don't resolve in the flash image. They read as 0x00. So **no custom init sequence is needed**:
  `model: ESP-VOCAT` with our cs/reset pins.
  (The vendor's `ST77916_T 1.8'' 360x360 initial code` INI and its Arduino demo use the same sequence.)
- The ESP-VOCAT model inverts its reset pin. This board does not, so `board.yaml` sets `reset_pin: {number: GPIO18, inverted: false}`.
- Orientation: the factory and vendor demos call `esp_lcd_panel_mirror(true, true)` and mirror touch X/Y. `board.yaml`
  sets `transform: mirror_x/mirror_y` on both display and touch. Not visually verified.
- Vendor demo pclk is 50 MHz; `board.yaml` uses 40 MHz (as ESPHome's JC3636W518 does). 80 MHz is probably fine but untested.

## Build notes

- ESPHome 2026.11.3 (developed on 2026.10.2), `framework: esp-idf` version `6.1.0` (native ESP-IDF toolchain, downloaded to
  `~/.cache/esphome/idf` on first build). ESPHome warns that this is not the recommended version. That is expected.
- Sound is not used, so the firmware has no audio components. Stock ESPHome 2026.10.2 rejects `i2s_audio` on the S31;
  to use sound, copy that component and add the ESP32-S31 to `I2S_PORTS` (2, from `I2S_LL_INST_NUM`) and
  `PDM_VARIANTS` (a patched copy is in the git history, up to commit 071c90f), and remove `unused_pins_low()`
  from `media_knob_power.h`.
- Secrets: ESPHome resolves `!secret` in an included file from `secrets.yaml` next to that file, falling back to
  `secrets.yaml` next to the main config, i.e. the repository root.
- Package items are extended in a project with `- id: !extend <id>` (e.g. turning on `scan:` for `i2c_bus`).

## Build / flash commands

```sh
esphome config  media-knob.local.yaml
esphome compile media-knob.local.yaml                     # first IDF 6.1 build downloads ~/.cache/esphome/idf
esphome upload  media-knob.local.yaml --device /dev/ttyACM0  # serial, writes the factory image at 0x0
esphome upload  media-knob.local.yaml --device <ip>          # OTA
esphome logs    media-knob.local.yaml --device <ip>
```

The first flash from factory firmware also erased the new NVS region, which overlaps the old `assets` partition:

```sh
uvx --from esptool esptool --chip esp32s31 --port /dev/ttyACM0 erase-region 0xf90000 0x70000
uvx --from esptool esptool --chip esp32s31 --port /dev/ttyACM0 write-flash 0x0 \
    .esphome/build/<device_name>/build/firmware.factory.bin
```

ESPHome partition table (16 MB): otadata 0x9000, phy_init 0xb000, app0 0x10000 and app1 0x7d0000 (7936K each),
nvs 0xf90000 (448K). The bootloader is at 0x2000 (S31).

Gotchas:
- **OTA rollback:** after an OTA the new image must run for 60 s (`safe_mode` success) before it is marked valid.
  Resetting it sooner (e.g. opening the serial port with DTR/RTS toggling) rolls back to the previous partition
  ("OTA rollback detected!").
- Logger runs on USB_SERIAL_JTAG, and opening the port with pyserial resets the chip.
- Expected warnings: framework version not recommended (6.1.0), OTA password vs encryption, strapping pins 37/61.
- Back up the factory firmware before the first flash:
  `uvx --from esptool esptool --chip esp32s31 --port /dev/ttyACM0 read-flash 0 0x1000000 factory.bin`,
  and restore it with `write-flash 0 factory.bin`.
