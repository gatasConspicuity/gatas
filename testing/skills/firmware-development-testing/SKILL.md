---
name: firmware-development-testing
description: Develop, build, flash, and validate OpenAce/GATAS firmware changes on desktop and RP2040/RP2350 hardware, including debugger-probe workflows, device configuration reset, and SystemGUI website testing.
---

# Firmware development and testing

Use this skill for firmware implementation and verification tasks that need desktop builds, physical-device testing, firmware installation, configuration reset, or SystemGUI testing. Work from the firmware repository root, obey its `AGENTS.md`, prefix shell commands with `rtk`, and inspect branch/status before changing files. Preserve all existing changes.

## Identify the target and baseline

Establish whether the hardware is RP2040/Pico W or RP2350/Pico 2 W from the board identity, device information, build configuration, or labeled hardware. Do not infer the MCU from a serial port name or debug probe alone. Record the board, firmware/build revision, time, power/network arrangement, and test purpose.

For network tests, get the device URL from the user or a currently open GATAS web interface. Never guess an IP address. For debugger tests, confirm the probe is attached to the intended target and its SWD wiring and voltage reference are correct before connecting or flashing.

Capture the configuration source and relevant state before a test. Firmware configuration has RAM, flash, and compiled-default sources. Use the INI endpoints on INI firmware. Avoid dumping secrets into logs or reports. The device API and persistence workflow are documented in `testing/skills/openace-device-testing/SKILL.md`; follow it for configuration snapshots and restoration.

## Desktop checks

Read the root `AGENTS.md` build instructions and run the focused desktop tests for the changed code. The usual aggregate test workflow is:

```sh
rtk run cmake -S src -B src/build_test -G Ninja
rtk run cmake --build src/build_test
rtk run ctest --test-dir src/build_test --output-on-failure
```

Keep the desktop test directory out of version control. Report build/test results separately from hardware observations. A passing build does not verify physical radios, sensors, networking, flash behavior, or UI rendering.

## Build firmware

Use the board-matched build:

- RP2040/Pico W: `rtk run sh src/pico/rp2040.sh Release`
- RP2350/Pico 2 W: `rtk run sh src/pico/rp2350.sh Release`

The scripts build the matching board. They copy the UF2 only if a BOOTSEL mass-storage drive is already mounted at the script's expected path (`/volumes/RPI-RP2` or `/volumes/RP2350`). `rp2040.sh` is not for Pico 2. Verify the selected CMake cache platform, board, local INI overlay, and generated UF2 before installation. If using a custom build directory, use the matching CMake platform and board explicitly and locate the resulting UF2 from the build output.

For SystemGUI changes, first run `rtk npm test` and build the frontend from `src/SystemGUI/`. Then regenerate the embedded web assets using the project script from the webserver directory:

```sh
cd src/lib/webserver
rtk run sh makeFs.sh
```

Only after that succeeds, build the matching firmware. `makeFs.sh` runs the frontend build and generates `gatas_fsdata.c`; verify that file changed as expected. Test the site in a browser and, when possible, against the running device.

## Install with a debugger probe

Use the debugger when the BOOTSEL drive workflow is unavailable and the installed OpenOCD/picotool version supports the target MCU. Do not substitute an RP2040 target script for an RP2350 target or assume a CMSIS-DAP probe means the target is RP2040. Check installed target scripts and tool support first.

Before writing flash, identify the MCU through the probe/tool, confirm it matches the selected UF2/ELF, and preserve the device's existing configuration if the test needs it. Prefer the SDK's supported picotool/OpenOCD programming workflow for that chip. Capture the exact tool command and success output. Reboot the board and verify the reported firmware/build identity and expected runtime behavior.

If the local debugger lacks target support, use the board's normal BOOTSEL method rather than patching or substituting an unrelated target configuration. A probe that can attach but cannot safely identify and program the MCU is not sufficient evidence for a successful flash.

## Reset configuration flash

Only erase configuration on the explicitly identified test device and when the task authorizes a reset. Capture relevant settings first and redact credentials. On firmware with the device action API, use the configuration erase action and restart, then verify the source is `Default`, persistent-store size is zero, and expected compiled defaults loaded. On INI builds, include the compiled local INI overlay in the expected defaults. Resetting configuration does not erase the firmware image or binary identity store.

Do not confuse configuration erase with full-chip erase. Do not erase program flash unless the user specifically requests it and the image/configuration recovery path is understood. Restore the starting configuration after the test unless the requested outcome is factory defaults, then verify it after reboot.

## Validate the website and editor

Use the browser the user requests or the currently open GATAS interface. Record the device URL from the page itself. For UI changes:

1. Load or refresh the running device UI after installing the candidate firmware.
2. Verify the new screen/action is present in the intended navigation location and absent from places where it should not appear.
3. Exercise the normal workflow: open the editor, confirm current configuration loads, make a reversible valid change, apply it, and verify it through a fresh UI/API read.
4. Exercise invalid configuration and confirm the UI shows an error while the prior device configuration remains intact.
5. Save to flash and reboot only when persistence is part of the task and the device/network interruption is acceptable; re-read the value afterwards.
6. Restore the baseline unless the task asks to leave the device in a changed state.

Keep automated browser tests, manual browser observations, API checks, and physical-device tests clearly distinguished. Do not claim a feature is validated from a successful page load alone.

## Report evidence

Report the exact hardware, firmware revision/build, tests run, installation method, and relevant observed results. State whether the build, flash, boot, website, editor apply, persistence, and reset checks each passed, failed, or were not run. Include remaining blockers and restoration status. Never call a test passed merely because a build completed or a write request returned success.
