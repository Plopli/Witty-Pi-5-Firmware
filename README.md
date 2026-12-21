# Witty-Pi-5-Firmware

> **`@Plopli` Fork (`plopli/v1.8`):** Hardened fork of upstream `uugear/Witty-Pi-5-Firmware` `v1.8` with IRQ/I2C bug fixes, reliability hardening, a 22-target ASan/UBSan host unit-test suite, and backwards-compatible I2C protocol extensions (`0x39–0x3A`, `0x48–0x4F`, `0xA661–0xA964`). Reports `(Firmware: V1.8-plopli)` in serial/log info while keeping numeric version registers at `1.8`. See [FORK_OVERVIEW.md](./FORK_OVERVIEW.md) and [docs/PROTOCOL_EXTENSIONS.md](./docs/PROTOCOL_EXTENSIONS.md).
>
> *AI-Assisted Development Disclosure:* Developed via an AI-assisted, human-directed workflow (Gemini / Antigravity) under `@Plopli`'s technical direction (human-owned architecture, protocol design, hardware root-cause analysis, line-by-line review, and live Raspberry Pi + Witty Pi 5 hardware testing; AI-assisted implementation drafting, mock/unit tests, and documentation).

This repository is for the firmware for [Witty Pi 5 HAT+](https://www.uugear.com/product/witty-pi-5/).

Witty Pi 5 HAT+ is an add-on board for Raspberry Pi that brings real-time clock (RTC) and power management functionalities to your Raspberry Pi. It can define the on/off sequence of your Raspberry Pi, perform power on/off actions based on temperature or voltage thresholds, and significantly reduce overall energy consumption. As a Mode 1 Power HAT+ board, Witty Pi 5 can deliver up to 5A current to Raspberry Pi and its peripherals.

![Witty Pi 5 Overview](https://www.uugear.com/wordpress/wp-content/uploads/2025/06/chart1.png)

# How to build
```bash
git clone https://github.com/uugear/Witty-Pi-5-Firmware.git

cd Witty-Pi-5-Firmware

git submodule update --init --recursive lib/pico-sdk

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target wp5fw_hat_plus --clean-first -j$(nproc)
```
Recommended verification:
```bash
python3 tools/verify_adc_start2.py build/wp5fw_hat_plus.elf
```
Three "PASS:" in output is considered as a good result.
