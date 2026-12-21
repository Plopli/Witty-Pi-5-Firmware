# Fork Overview — `Witty-Pi-5-Firmware` (`@Plopli` `plopli/v1.8`)

This branch builds on upstream [`uugear/Witty-Pi-5-Firmware`](https://github.com/uugear/Witty-Pi-5-Firmware) `v1.8` (`e912722`) with surgical IRQ/I2C bug fixes, reliability hardening, a host-side Unity + FFF unit-test harness, and backwards-compatible I2C protocol extensions.

> **Upstream Compatibility & Version Reporting:** All changes maintain **100% backwards compatibility with stock UUGear v1.8 host software**. Numeric version registers (`I2C_FW_VERSION_MAJOR = 1`, `I2C_FW_VERSION_MINOR = 8`) are unchanged, while `PRODUCT_INFO_STR` identifies this build as `(Firmware: V1.8-plopli)` in serial/log output. Small, targeted Tier-1 pull requests will be submitted cleanly off `upstream/main`.

---

## Scope of Changes (4 Tiers)

### Tier 1 — Surgical Bug Fixes & IRQ/I2C Hardening
- **Non-blocking, deferred IRQ & timer architecture:** Eliminated `sleep_us()` inside interrupt handlers; deferred `I2C_ADMIN_SHUTDOWN`, user button, TMP112 alert, timer alarm callbacks (`src/action_scheduler.{c,h}`), Default ON startup delay, and power-cycle restart out of IRQ context.
- **I2C1 slave reliability & framing:**
  - Drain pending RX FIFO bytes before firing `I2C_SLAVE_FINISH` on `STOP_DET` in `compat/pico_i2c_slave/wp5_i2c_slave.c`.
  - Reset `i2c_index` on `I2C_SLAVE_FINISH` and after each single-byte `0x43` upload write so queued writes self-sync cleanly.
  - Gate `BOOTSEL` QSPI polling, periodic `I2C0` RTC/POWMAN syncs, and 1 s ADC polling during active file transfers (`i2c_is_file_transfer_active()`), and suppress background `conf`/`log` flash flushes during active `0x43` uploads.
  - Ignore `I2C_ADMIN_DIR` / `I2C_ADMIN_UPLOAD` / `I2C_EXT_PARAM` mutations while an admin command is busy.
  - Bound `i2c_unpack_filename()` scans/outputs, reject path traversal, and avoid purging the source script in `apply_schedule_script()`.
  - Use monotonic clock timing for I2C quiet-window and heartbeat throttling (immune to DST rollbacks).
- **Alarm, RTC, DST, ADC & Power correctness:**
  - Fix the `0`-second startup/shutdown alarm wake race (`add_alarm_in_us(0)` synchronous IRQ race) and wrap timer arm-and-store calls in IRQ-safe critical sections.
  - Guard unconfigured alarms, use standard timeline comparisons, validate I2C transfer lengths and BCD values, clamp negative timestamps / pre-2000 POWMAN writes, and schedule deferred alarm updates on seconds changes.
  - Check adjacent months across month/year boundaries in `dst_configured_alarm_ready()`.
  - Sign-extend negative TMP112 temperature setpoints.
  - Apply signed `CONF_ADJ_*` calibration offsets with safe `[0, 32767]` clamping in `src/adc.c`, and disable interrupts across ADC mux select and `wp5_adc_convert5_start2()`.
  - Gate low-voltage shutdown and `vin_recoverable` on `STATE_ON`, clamp zero `CONF_PULSE_INTERVAL` to `1 s`, cancel prior toggle alarms in LED/dummy-load controllers, and clear scratch context + restore USB/stdio on failed hibernate entry.
- **Memory, Flash, MSC, Script, Log & Watchdog hardening:**
  - Prevent stack overflow and `vsnprintf` over-read in `debug_log()`, eliminate ring-buffer wrap OOB reads, protect `log_write()` with IRQ lock, and cap `/log/WittyPi5.log` at `256 KiB` with single-file rotation (`.1`).
  - Prevent buffer overflows in `conf_serialize()` / `load_from_file()`, preserve callbacks by key, prune unknown keys on sync/reset, and reject empty/overflowing `parse_uint8()` values.
  - Heap-allocate the `Action[WPI_MAX_ACTIONS]` buffer in `convert_wpi_to_act()`, validate dates, guard zero-period scripts, allow scheduling the final single remaining action, close `act_file` on header write failure, and widen `.act`/`.skd` line buffers.
  - Honor byte offsets and bounds-check USB MSC / flash I/O, remount FatFs *after* flash writes, clamp pre-1980 years and fix operator precedence in `get_fattime()`, and check `f_write()`/`f_close()` return codes in `file_admin_upload()`.
  - Bound internal `I2C0` transfers to `10 ms` timeouts and coalesce RTC-to-POWMAN syncs over a `100 ms` window.
  - Enable the RP2350 hardware watchdog (`8000 ms`, disabled immediately prior to POWMAN hibernation and re-enabled on entry failure).
  - Throttle BOOTSEL QSPI polling (`20 ms`) with time-based long-press detection (`3 s`).

### Tier 2 — Reliability & Host Unit-Test Harness
- **Host Unit & Regression Suite (`tests/CMakeLists.txt`):** `25` CTest targets (`3` DST regression tests + `22` Unity + FFF unit test suites, **`191` Unity tests**) compiled and run under **ASan/UBSan** (`-DWP5_ENABLE_SANITIZERS=ON`).
- **Standalone DST Regression Runner:** `bash tests/run_dst_tests.sh`.
- **ADC `START2` Assembly Verifier:** `python3 tools/verify_adc_start2.py` verifies `wp5_adc_convert5_start2` Flash XIP placement, `0 mod 8` phase alignment, and all `52` instruction bytes across all four ELFs (`wp5fw_hat_plus.elf`, `wp5fw_mini.elf`, `wp5fw_hat_plus_ota.elf`, `wp5fw_mini_ota.elf`).

### Tier 3 — Backwards-Compatible I2C Protocol Extensions & Live A/B OTA
- Adds capability-advertised registers `0x39–0x3A`, `0x48–0x4F`, extended admin opcodes `0xA661–0xA964`, transfer heartbeat credit, and `powman_hw->scratch[1..3]` persistence for failover/watchdog counters, warm-handoff state, and `action_reason`.
- Adds **Live Zero-Downtime A/B I2C OTA** (`WP5_CAP_OTA_EXT = 0x08`, `I2C_EXT_CAPS = 0x0F`, opcodes `0xB065–0xB66B`):
  - RP2350 16 MiB A/B partition table (`partitions.json`): 8 KiB PT (`0x000000..0x001FFF`), 988 KiB Slot A (`0x002000..0x0F8FFF`), 988 KiB Slot B (`0x0F9000..0x1EFFFF`), untouched 14 MiB FAT12 (`0x1F0000..0xFEFFFF`, read via untranslated XIP `0x1C000000`).
  - One-time USB BOOTSEL install via `build/wp5fw_{hat_plus,mini}_factory.uf2` (preserves existing `/conf`, `/log`, `/schedule`), followed by live updates over I2C with `build/wp5fw_{hat_plus,mini}_ota.{uf2,bin}`.
  - Glitch-free `PADS_BANK0.ISO` warm-reboot handoff on `GP13`/`GP12` (`src/warm_reboot.{c,h}`) keeps the Raspberry Pi powered across `rom_reboot()`, with a `15 s` monotonic TBYB rollback guard.
- Full specification: [docs/PROTOCOL_EXTENSIONS.md](./docs/PROTOCOL_EXTENSIONS.md).

### Tier 4 — Hardware Verification Summary
- Verified on physical **Raspberry Pi 3 + Witty Pi 5 HAT+** hardware across:
  - Extended soak testing (continuous telemetry polling, log/schedule transfers, concurrent reads/writes).
  - Controlled reboot and poweroff cycles.
  - POWMAN deep-sleep hibernation with scheduled `:00` / `:15` / `:30` RTC wakes (including `0`-second countdown wake verification).
  - Live zero-downtime I2C OTA: `.bin` (`B → A`) and `.uf2` (`A → B`) updates completed in **`15.59 s`** with continuous Pi uptime and zero `dmesg` errors; glitch-free **`15 s` TBYB auto-rollback** (`--no-commit`) rolled back `B → A` (`Warm reboot handoff OK ... slot=0 tbyb=0`) with zero Pi reboot; board-mismatch (`0x52` on `0x51`) and factory UF2 (`0xE48BFF57`) safety guards blocked unsafe images prior to flashing.
  - **Raspberry Pi 3 (BCM2837) Note:** The stock `i2c-bcm2835` hardware controller has known clock-stretching errata that can corrupt multi-byte/stream I2C transfers with the RP2350 slave. On RPi 3 hardware, switching bus 1 to software `i2c-gpio` in `/boot/firmware/config.txt` (or `/boot/config.txt`) avoids these errata:
    ```ini
    dtoverlay=i2c-gpio,bus=1,i2c_gpio_sda=2,i2c_gpio_scl=3,i2c_gpio_delay_us=5
    ```

---

## Companion Repositories

- [Witty-Pi-5-Software (`@Plopli` fork)](https://github.com/Plopli/Witty-Pi-5-Software) — `wp5d` NDJSON Unix-socket daemon, `wp5ctl` CLI, NTP-aware RTC sync, and auto-detected extended protocol support (with full stock v1.8 fallback).
- [witty-pi-5-exporter](https://github.com/Plopli/witty-pi-5-exporter) — Standalone zero-dependency Go Prometheus exporter reading exclusively from `/run/wp5d/wp5d.sock`.

---

## AI-Assisted Development Disclosure

This fork was developed via an **AI-assisted, human-directed workflow** (Gemini / Antigravity) under the technical direction of a human engineer (`@Plopli`):
- **Human-owned:** architecture, protocol design, hardware root-cause analysis, line-by-line review, and live physical testing on Raspberry Pi + Witty Pi 5 hardware.
- **AI-assisted:** implementation drafting, host-side mock/unit test generation, and documentation.
