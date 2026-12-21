# Extended I2C Protocol Specification (`0x39–0x3A`, `0x48–0x4F`, `0xA661–0xA964`)

This document specifies the backwards-compatible I2C slave protocol extensions added in the `@Plopli` `plopli/v1.8` firmware branch (source of truth: `src/i2c.h`, `src/i2c.c`, `src/hibernate.c`, `src/power.c`, `src/conf.c`).

---

## 1. Stock v1.8 Compatibility Guarantees

- All upstream read-only registers (`0x00–0x0F`), configuration registers (`0x10–0x38`), admin/heartbeat/shutdown registers (`0x40–0x47`), virtual proxied RX8025/TMP112 registers (`0x50–0x67`), and all 16 upstream admin opcodes (`0x17F0–0xA560`) remain unchanged.
- `I2C_FW_VERSION_MAJOR` (`0x01`) = `1` and `I2C_FW_VERSION_MINOR` (`0x02`) = `8`.
- `PRODUCT_INFO_STR` (emitted by `0x17F0` / serial log) reports `(Firmware: V1.8-plopli)` to clearly distinguish fork builds from stock UUGear releases.
- Hosts discover optional extensions by reading `I2C_EXT_MAGIC` (`0x48`) and `I2C_EXT_CAPS` (`0x49`). On stock v1.8 firmware, `0x48` does not return `0xA5`.

---

## 2. Capability Discovery & Parameter Registers (`0x48–0x4A`)

| Addr | Macro | Access | Value / Behavior |
| :--- | :--- | :--- | :--- |
| `0x48` | `I2C_EXT_MAGIC` | RO | Always returns `WP5_EXT_MAGIC` (`0xA5`). |
| `0x49` | `I2C_EXT_CAPS` | RO | Bitmask of supported extension groups (currently `0x07`). |
| `0x4A` | `I2C_EXT_PARAM` | RW | `uint8_t` parameter register (default `0`). Writes are ignored while an admin command is pending or running. Currently used by `0xA762` (log tail size in KiB; `0` defaults to `8` KiB). |

### Capability Bitmask (`I2C_EXT_CAPS`)

| Bit | Macro | Mask | Feature Group |
| :--- | :--- | :--- | :--- |
| `0` | `WP5_CAP_LOG_EXT` | `0x01` | RAM log snapshot (`0xA661`), flash log tail (`0xA762`), log truncate (`0xA863`) |
| `1` | `WP5_CAP_TRANSFER_EXT` | `0x02` | Download chunk resend (`0xA964`), length-prefixed burst upload (`0x4E–0x4F`), transfer heartbeat credit |
| `2` | `WP5_CAP_TELEMETRY_EXT` | `0x04` | Status flags (`0x4B`), persisted failover/watchdog counters (`0x4C–0x4D`), low-voltage debounce (`0x39`), early GP11 power-cut (`0x3A`) |

---

## 3. Extended Configuration Registers (`0x39–0x3A`)

Backed by `/conf/WittyPi5.conf` and persisted alongside standard configuration registers:

| Addr | Macro | JSON Key | Default | Valid Range | Behavior |
| :--- | :--- | :--- | :--- | :--- | :--- |
| `0x39` | `I2C_CONF_LOW_VOLTAGE_DEBOUNCE` | `"lowVoltageDebounce"` | `0` | `0..60` | Consecutive `1 s` low-voltage polls required before shutdown (`0` preserves immediate stock confirmation on first low poll; counter resets on recovery). |
| `0x3A` | `I2C_CONF_EARLY_POWER_CUT` | `"earlyPowerCut"` | `0` | `0..1` | When `1`, in `STATE_STOPPING`, cuts Raspberry Pi power after 2 consecutive `1 s` low `GP11` (3.3 V sense) reads instead of waiting the full `CONF_POWER_CUT_DELAY` (preserves reboot restart and falls back to `CONF_POWER_CUT_DELAY` if `GP11` remains high). |

---

## 4. Extended Telemetry Registers (`0x4B–0x4D`) & POWMAN Persistence

| Addr | Macro | Access | Value / Behavior |
| :--- | :--- | :--- | :--- |
| `0x4B` | `I2C_EXT_STATUS_FLAGS` | RO | Bitfield: `b0` `WP5_EXT_FLAG_RPI_3V3_PRESENT` (cached `GP11`, updated in thread context), `b1` `WP5_EXT_FLAG_HW_WATCHDOG_REBOOT` (last RP2350 boot caused by hardware watchdog), `b2` `WP5_EXT_FLAG_VIN_RECOVERABLE`, `b3` `WP5_EXT_FLAG_USB_MSC_MOUNTED`. |
| `0x4C` | `I2C_EXT_FAILOVER_COUNT` | RO | Saturating `uint8_t` (`0..255`) count of `VUSB <-> VIN` power source failovers while powered. |
| `0x4D` | `I2C_EXT_WATCHDOG_RESETS` | RO | Saturating `uint8_t` (`0..255`) count of `ACTION_REASON_MISSED_HEARTBEAT` power cycles. |

### `powman_hw->scratch[1]` Persistence (`src/hibernate.c`)

To preserve the two saturating 8-bit telemetry counters across RP2350 POWMAN deep-sleep hibernation cycles without wearing flash, they are packed into `powman_hw->scratch[1]` (`HIBERNATE_SCRATCH_TELEMETRY`):

```text
bits [31:24]: 0x00 (reserved)
bits [23:16]: 0x5A (HIBERNATE_TELEMETRY_MAGIC, mask 0xFF0000u)
bits [15:8] : failover_count (uint8_t)
bits [7:0]  : watchdog_reset_count (uint8_t)
```

Packed expression: `0x5A0000u | (failover_count << 8) | watchdog_reset_count`. Cleared on cold reset and on failed hibernate entry.

---

## 5. Burst Upload Registers (`0x4E–0x4F`) & Transfer Heartbeat Credit

| Addr | Macro | Access | Value / Behavior |
| :--- | :--- | :--- | :--- |
| `0x4E` | `I2C_EXT_BURST_MAX` | RO | Maximum burst payload size in bytes (`WP5_UPLOAD_BURST_MAX = 32`). |
| `0x4F` | `I2C_ADMIN_UPLOAD_BURST` | WO | Length-prefixed burst upload frame: `[0x4F, len, b0, ..., b_{len-1}]` where `1 <= len <= 32`. Self-syncs across coalesced RX FIFO frames; invalid lengths (`0` or `> 32`) are discarded until `STOP`. Leaves legacy `0x43` single-byte self-syncing uploads unchanged. |

### Implicit Transfer Heartbeat Credit

While `current_rpi_state` is `STATE_ON` or `STATE_STARTING`, accesses to `I2C_ADMIN_DOWNLOAD` (`0x42`), `I2C_ADMIN_UPLOAD` (`0x43`), and `I2C_ADMIN_UPLOAD_BURST` (`0x4F`) credit a monotonic-throttled (`500 ms`) implicit heartbeat so long file/log transfers never falsely trip the missed-heartbeat watchdog.

---

## 6. Extended Admin Command Opcodes (`0xA661–0xA964`)

Written as `I2C_ADMIN_PASSWORD` (`0x44`) = high byte, then `I2C_ADMIN_COMMAND` (`0x45`) = low byte (same handshake and `I2C_ADMIN_CONTEXT` `0x41` status codes as standard opcodes):

| Opcode | Macro | Dir Required | Behavior |
| :--- | :--- | :--- | :--- |
| `0xA661` | `I2C_ADMIN_PWD_CMD_LOG_RAM_SNAPSHOT` | Any (ignored) | Takes an IRQ-safe chronological snapshot of the `8 KiB` RAM log ring buffer into `ram_snapshot_buf[8192]` without touching FatFs or pausing `I2C1`. Served via standard `<LLLL\|content\|HH>` chunked download (`0x42` / `0xA560`). |
| `0xA762` | `I2C_ADMIN_PWD_CMD_LOG_TAIL` | Any (ignored) | Tails the last `I2C_EXT_PARAM` KiB (`0` → `8` KiB default) from `/log/WittyPi5.log` as a chunked download (`0x42` / `0xA560`). |
| `0xA863` | `I2C_ADMIN_PWD_CMD_LOG_TRUNCATE` | Any (ignored) | Ejects USB MSC if mounted, truncates `/log/WittyPi5.log`, removes `/log/WittyPi5.log.1`, advances `file_idx`, and clears any active log download session. |
| `0xA964` | `I2C_ADMIN_PWD_CMD_DOWNLOAD_RESEND` | Active download | Rewinds `download_buffer_index` to `0` so the host can re-read the currently staged data chunk or EOF packet without advancing the file offset. |
