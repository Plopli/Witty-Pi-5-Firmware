# Extended I2C Protocol Specification (`0x39–0x3A`, `0x48–0x4F`, `0xA661–0xA964`, `0xB065–0xB66B`)

This document specifies the backwards-compatible I2C slave protocol extensions and live A/B OTA protocol added in the `@Plopli` `plopli/v1.8` firmware branch (source of truth: `src/i2c.h`, `src/i2c.c`, `src/hibernate.c`, `src/warm_reboot.h`, `src/warm_reboot.c`, `src/ota.h`, `src/ota.c`, `src/power.c`, `src/conf.c`, `partitions.json`).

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
| `0x49` | `I2C_EXT_CAPS` | RO | Bitmask of supported extension groups (currently `0x0F`). |
| `0x4A` | `I2C_EXT_PARAM` | RW | `uint8_t` parameter register (default `0`). Writes are ignored while an admin command is pending or running. Currently used by `0xA762` (log tail size in KiB; `0` defaults to `8` KiB). |

### Capability Bitmask (`I2C_EXT_CAPS`)

| Bit | Macro | Mask | Feature Group |
| :--- | :--- | :--- | :--- |
| `0` | `WP5_CAP_LOG_EXT` | `0x01` | RAM log snapshot (`0xA661`), flash log tail (`0xA762`), log truncate (`0xA863`) |
| `1` | `WP5_CAP_TRANSFER_EXT` | `0x02` | Download chunk resend (`0xA964`), length-prefixed burst upload (`0x4E–0x4F`), transfer heartbeat credit |
| `2` | `WP5_CAP_TELEMETRY_EXT` | `0x04` | Status flags (`0x4B`), persisted failover/watchdog counters (`0x4C–0x4D`), low-voltage debounce (`0x39`), early GP11 power-cut (`0x3A`) |
| `3` | `WP5_CAP_OTA_EXT` | `0x08` | Live zero-downtime RP2350 A/B I2C OTA (`0xB065–0xB66B`), `PADS_BANK0.ISO` warm-reboot handoff, 15 s TBYB rollback guard |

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

### `powman_hw->scratch[1..3]` Persistence (`src/hibernate.c`, `src/warm_reboot.c`)

To preserve runtime state across POWMAN deep-sleep hibernation and warm OTA reboots without wearing flash:

- **`powman_hw->scratch[1]`** (`HIBERNATE_SCRATCH_TELEMETRY` / `WARM_REBOOT_TELEMETRY_SCRATCH_IDX`):
  ```text
  bits [31:24]: 0x00 (reserved)
  bits [23:16]: 0x5A (HIBERNATE_TELEMETRY_MAGIC, mask 0xFF0000u)
  bits [15:8] : failover_count (uint8_t)
  bits [7:0]  : watchdog_reset_count (uint8_t)
  ```
  Packed expression: `0x5A0000u | (failover_count << 8) | watchdog_reset_count`. Cleared on cold reset and failed hibernate entry.
- **`powman_hw->scratch[2]`** (`WARM_REBOOT_SCRATCH_IDX`): warm-handoff token (`0x50570000u`, `'PW' << 16`):
  - `b0`: `gp13_high` (`GPIO_PI_POWER_CTRL`)
  - `b1`: `gp12_high` (`GPIO_DCDC_ENABLE`)
  - `b2`: `rpi_was_on`
  - `b3`: `rollback_reboot`
  - `b8..b15`: saved `power_mode` (`0=VUSB`, `1=VIN`, `255=NONE`)
- **`powman_hw->scratch[3]`** (`WARM_REBOOT_REASON_SCRATCH_IDX`): preserved `action_reason` byte (`0x52450000u | action_reason`, `'RE' << 16`).

Both `scratch[2]` and `scratch[3]` are cleared immediately upon early-boot decode so an unexpected subsequent reset never re-enters warm handoff.

---

## 5. Burst Upload Registers (`0x4E–0x4F`) & Transfer Heartbeat Credit

| Addr | Macro | Access | Value / Behavior |
| :--- | :--- | :--- | :--- |
| `0x4E` | `I2C_EXT_BURST_MAX` | RO | Maximum burst payload size in bytes (`WP5_UPLOAD_BURST_MAX = 32`). |
| `0x4F` | `I2C_ADMIN_UPLOAD_BURST` | WO | Length-prefixed burst upload frame: `[0x4F, len, b0, ..., b_{len-1}]` where `1 <= len <= 32`. Accepts raw binary bytes `0x00..0xFF` into `upload_buffer[4128]` (fits a 4 KiB OTA page + header + CRC-32). Self-syncs across coalesced RX FIFO frames; invalid lengths (`0` or `> 32`) are discarded until `STOP`. Leaves legacy `0x43` single-byte self-syncing uploads unchanged. |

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

---

## 7. Live Zero-Downtime A/B I2C OTA Protocol (`0xB065–0xB66B`)

### RP2350 16 MiB A/B Partition Map (`partitions.json`)

| Partition | Flash Range | Size | Notes |
| :--- | :--- | :--- | :--- |
| Partition Table | `0x000000..0x001FFF` | `8 KiB` | Protected from raw OTA writes (`flash_offset < 0x2000` rejected) |
| `0` (`"A"`) | `0x002000..0x0F8FFF` | `988 KiB` | `rp2350-arm-s`, `S(rw) NSBOOT(rw) NS(rw)` |
| `1` (`"B"`) | `0x0F9000..0x1EFFFF` | `988 KiB` | `rp2350-arm-s`, linked `["a", 0]` to Partition 0 |
| `2` (`"FAT12"`) | `0x1F0000..0xFEFFFF` | `14 MiB` | Ignored during boot; read via `XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE` (`0x1C000000`) |

Raw OTA flash writes (`flash_write_4k_sector_raw()`) require `4 KiB` alignment and strictly enforce `0x002000 <= offset` and `offset + 4096 <= 0x1F0000`.

### Glitch-Free Warm Handoff & 15 s TBYB Rollback Guard (`src/warm_reboot.c`)

1. Before calling `rom_reboot()`, `warm_reboot_execute()` pauses `I2C1`, writes `powman_hw->scratch[1..3]`, sets `PADS_BANK0.ISO = 1` on active `GP13` / `GP12`, executes `__dsb()`, disables the `8 s` hardware watchdog, and triggers BootROM reboot.
2. At the very top of `main()` (before FatFs/conf/GPIO/power init), `warm_reboot_early_init()` decodes and clears `scratch[2..3]`, restores `SIO` output latch/enable and `IO_BANK0` `GPIO_FUNC_SIO` while `ISO == 1`, then clears `OD | ISO`, keeping the Raspberry Pi powered with zero glitch. `hw_watchdog_reboot` (`0x4B` bit 1) is suppressed for planned handoffs.
3. On an uncommitted TBYB boot (`BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING`), `warm_reboot_tbyb_process_task()` arms a `15 s` monotonic deadline; if `0xB56A` (`OTA_COMMIT`) is not received in time, it triggers a glitch-free normal warm reboot so BootROM automatically rolls back to the previous non-TBYB slot while keeping `GP13`/`GP12` latched HIGH.

### OTA Admin Opcodes (`0xB065–0xB66B`)

All multi-byte fields are **little-endian**. `upload_buffer_index` is reset to `0` after every `OTA_BEGIN` / `OTA_WRITE_PAGE`. An active OTA session suppresses background `log`/`conf` flash flushes and auto-aborts after `60 s` of inactivity.

| Opcode | Macro | Request Payload (`upload_buffer`) | Behavior |
| :--- | :--- | :--- | :--- |
| `0xB065` | `I2C_ADMIN_PWD_CMD_OTA_INFO` | None (dir-independent) | Stages JSON into the standard `<LLLL\|json\|HH>` chunked download stream: `partitioned`, `active_slot`, `target_slot`, `tbyb_pending`, `slot_size`, `product_id`, `ota_state`, `written_pages`, `total_pages`. |
| `0xB166` | `I2C_ADMIN_PWD_CMD_OTA_BEGIN` | `48` B: `magic[4]="WOTA"`, `proto_ver=1`, `product_id:u8`, `flags:u16` (`b0=require_tbyb`), `image_size:u32`, `expected_sha256[32]`, `crc32:u32` | Rejects bad magic/ver/CRC, unpartitioned flash, pending uncommitted TBYB, mismatched `product_id`, oversize/undersize image, or non-`STATE_ON`. Ejects USB MSC and transitions to `RECEIVING`. |
| `0xB267` | `I2C_ADMIN_PWD_CMD_OTA_WRITE_PAGE` | `[page_index:u16][payload_len:u16][data[payload_len]][crc32:u32]` (`1..4096` B) | Verifies CRC-32 over header + data, pads trailing bytes of the final page with `0xFF`, writes `target_start + page_index * 4096` via `flash_write_4k_sector_raw()`, marks `page_bitmap`, and credits Pi heartbeat. |
| `0xB368` | `I2C_ADMIN_PWD_CMD_OTA_VERIFY` | None | Requires all `total_pages` bits set. Streams FIPS 180-4 SHA-256 from `0x1C000000 + target_start` (feeding watchdog every 16 KiB), checks Cortex-M33 vector table (`SP` in SRAM, Thumb reset vector in XIP), RP2350 `IMAGE_DEF` marker `0xFFFFDED3`, and TBYB bit `0x8000` (if `require_tbyb` set). Transitions to `VERIFIED`. |
| `0xB469` | `I2C_ADMIN_PWD_CMD_OTA_APPLY` | None | Requires `VERIFIED` and `STATE_ON`. Flushes pending config/logs/POWMAN sync, ejects USB MSC, sets `0x41 = 0x00`, waits `50 ms` (feeding watchdog), then calls `warm_reboot_execute(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE, XIP_BASE + target_start, 0, false)`. |
| `0xB56A` | `I2C_ADMIN_PWD_CMD_OTA_COMMIT` | None | Idempotent if not TBYB-pending. Otherwise calls `flash_explicit_buy_safe()` (`rom_explicit_buy()`) and clears the `15 s` rollback timer. |
| `0xB66B` | `I2C_ADMIN_PWD_CMD_OTA_ABORT` | None | Clears session state and `upload_buffer_index`, returning to `IDLE`. |

### Initial Installation vs Live Updates

- **One-time install (USB BOOTSEL):** Flash `build/wp5fw_hat_plus_factory.uf2` (or `wp5fw_mini_factory.uf2`) to write the partition table + non-TBYB Slot A while preserving the existing 14 MiB FAT12 volume.
- **Subsequent updates (Live I2C OTA):** Use `wp5ctl firmware update build/wp5fw_hat_plus_ota.uf2` (or `.bin`) from the companion `Witty-Pi-5-Software` package.
