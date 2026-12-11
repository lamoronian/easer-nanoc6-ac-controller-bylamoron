# Easer NanoC6 AC Controller

The Japanese [README.md](README.md) is the main README; this is its English companion.

A Windows installer, which also carries the firmware, is on the [Releases](https://github.com/lamoronian/easer-nanoc6-ac-controller-bylamoron/releases) page. It is not signed, so Windows may warn that the publisher cannot be verified.

**This project is at the testing stage.** It has been checked only with an M5NanoC6 and a Unit IR, a Daikin air conditioner driven by the ARC469A19 remote, Apple Home, and an IKEA TIMMERFLOTTE thermometer. Removing the thermometer registration from the app has not been tried on a real device yet.

A set of per-model definition files for air-conditioner infrared (IR) remote signals, a C++17 core (independent of Arduino) and a Rust tool (`irdef`) that encode and decode those signals from the definition files, and the Arduino firmware for the M5NanoC6 (`firmware/ir_ac`) that sends them and appears in Apple Home as a Matter room air conditioner. The first definition is `models/daikin/arc469a19` (with its captured data and expected values); the contributor guide is `docs/model-format.md`.

How to write a definition file: see [docs/model-format.md](docs/model-format.md) (in Japanese).
To check a definition against its captured data, run `cargo run --manifest-path tools/irdef/Cargo.toml -- check models/daikin/arc469a19` (the build needs a C++ compiler; on Windows, install LLVM, which provides `clang-cl`, as described in docs/model-format.md).
To check every model, run `cargo run --manifest-path tools/irdef/Cargo.toml -- check-all models`.

The Rust code is a Cargo workspace at the repository root: `crates/irdef` is the shared library (C++ core bindings, model checks, the device link) and `tools/irdef` is the command-line tool. Build output goes to `target/` at the repository root (for example `target/debug/irdef`).

The state signal of `models/daikin/arc469a19` is now written with `protocol: { timing: daikin }`, using the same frame layout as IRremoteESP8266 DAIKIN312. A protocol may name either a `library` or a `timing`, but not both.

## Talking to the device

`irdef device <port> [--yes] [--verbose] <sub>` talks to the firmware over USB serial (115200 bps; DTR and RTS are held low so the board is not reset). Run it as `cargo run --manifest-path tools/irdef/Cargo.toml -- device COM3 info`. Sub-commands that erase data or reboot ask for confirmation unless `--yes` is given. `--verbose` also shows the device's log lines.

| Sub-command | What it does |
|---|---|
| `info` | Firmware name and version, uptime, free heap, and the stored model (name, CRC32). |
| `model-put <model.yaml\|model.json>` | Sends a model definition (YAML is converted like `irdef convert`) and stores it. The device reboots to apply it. |
| `model-get` | Prints the stored definition. |
| `model-erase` | Erases the stored definition and the saved AC state, then reboots. The Matter registration stays, so Apple Home shows the accessory as "No Response" until you send a definition again with `model-put`. |
| `get` | Current AC state and counters. |
| `set <field>=<value>...` | Changes AC fields and sends the signal, e.g. `set power=true temp=24 mode=cool`. Values are read as `true`/`false`, an integer, or else a string. |
| `command <name>` | Sends a one-shot command defined by the model. |
| `pairing` | Prints the 11-digit manual pairing code and shows the QR code in the terminal. Nothing is written to a file. |
| `decommission` | Removes the Matter registration, then reboots. Refused with `no_matter` while the device has no definition; run `model-put` first. |
| `regen-code` | Generates a new pairing code (only while not registered with Matter), then reboots. |
| `reset-state` | Resets the saved AC state to the defaults. |
| `erase-all` | Erases the AC state, the stored definition and the Matter registration, then reboots. Refused with `no_matter` while the device has no definition; run `model-put` first. The pairing code stays the same afterwards (use `regen-code` to change it). |
| `reboot` | Reboots the device. |

The firmware handles only `timing` (pulse-distance) definitions and rejects `library` definitions.

Before you send the definition of a different model, remove the accessory from Apple Home first (see section 4.2 of the design document); otherwise Home keeps the old model's accessory.

If the device seems to restart, look at the `[BOOT] ... reset=<reason>` line it prints at start (`--verbose`, or `tools\build.ps1 monitor`). In tests, opening the port did not reset the board: not on the first open after the PC started, not right after plugging it in, and not across about 30 open/close cycles. Restarts with `reset=poweron` while the USB device disappears for about 2 seconds are a power problem, not the serial port; try another USB cable or port. Right after plugging in, the first request can time out while the board is still starting; wait a second and try again.

## Building and flashing the firmware

Put `arduino-cli.exe` in `tools/bin/` (it is not included in the repository), then run from the repository root:

| Command | What it does |
|---|---|
| `tools\build.ps1 compile` | Compiles `firmware/ir_ac` only. |
| `tools\build.ps1 upload -Port COM3` | Writes the last compiled build (flash is not erased). |
| `tools\build.ps1 flash -Port COM3` | `compile`, then `upload`. |
| `tools\build.ps1 monitor -Port COM3` | Serial monitor (DTR and RTS are held low so the board is not reset). |
| `tools\build.ps1 ports` | Lists the connected ports. |
| `tools\build.ps1 erase -Port COM3` | Erases the whole flash, including the Matter registration, the Thread data and the saved state. Asks you to type `ERASE`. |

The PC tests of the firmware's Arduino-free code are run with `tools\test_firmware.ps1` (needs LLVM `clang++`); the core's tests with `tools\test_core.ps1`.

See "Things to know" below for what Apple Home shows (room temperature and the uncertified-accessory notice).

## Using it in Apple Home

- Fan: Home's fan slider is cut into equal bands. If the model has an `auto` fan value, the lowest band is auto and the bands above it are speeds 1..N (with 5 speeds: 1-16 % auto, 17-33 % speed 1, 34-50 % speed 2, 51-66 % speed 3, 67-83 % speed 4, 84-100 % speed 5). Without `auto`, the whole slider is speeds 1..N. 0 % is ignored because the air conditioner cannot stop its fan.
- Temperature: cooling and heating each keep their own set temperature. When you switch between them, Home sends the previous mode's temperature, but the device sends the temperature last used in the new mode (kept in RAM only, so after a reboot the current mode's temperature comes from the saved state and the other mode starts from the default, cool 26 / heat 20).

## The PC app

The PC app (`app/`) does what `irdef device` and `tools\build.ps1` do, from a window. It talks to the device over USB serial and has a Japanese and an English screen (the language follows the OS, or is chosen at the top right). Connect with the bar at the top (choose a port, then "Connect"); the tabs are:

| Tab | What it does |
|---|---|
| Getting started | The order for a first-time user (connect the Unit IR, flash, choose a model, register in Apple Home, operate), with buttons to the tabs and a 3D picture of where the Unit IR plugs into the M5NanoC6. |
| Flash | Writes the firmware that ships with the app to the board on the chosen port. "Update" rewrites the app only and keeps the Matter registration, the pairing code and the stored model; it works only on a board that already runs this firmware (it keeps the board's partition table and bootloader), so the tab recommends it only then and otherwise asks first. "First-time write" erases the whole flash first and is the one for a new board or a board with other firmware; it asks for confirmation twice. After a write the app connects to the board to check that it starts, and says so when it could not ("written but not verified"). It also shows the name and version of the firmware on the device. |
| Model & pairing | Lists the model definitions (the bundled ones and the folders you add) and sends one to the device; the device restarts and the app reconnects. "Check" tests a definition against its captured signals on this computer, without the device. It also shows the Matter registration status and, only when you press the button, the pairing code and QR code for Apple Home (nothing is copied or logged), and a picture of the device button that deletes the registration. |
| Control | Shows the fields and commands of the model stored on the device, reads the state every 3 seconds, and sends only the fields you changed. Fields that do not apply to the current settings are greyed out. |
| Room temperature | Shows the room temperature the device reports to Apple Home (a fixed 25 °C until a thermometer is registered) and how the thermometer is doing. It finds thermometers in pairing mode, registers one with its pairing code, and removes the registration. |
| Make a definition | Builds a model definition for a remote that has none: it asks for the remote's buttons in order, captures each signal with the device, analyses the bits, lets you name the fields, and saves a model folder (`model.yaml`, `captures.txt`, `expect.txt`) that you can then pick in "Model & pairing". Work is saved at every step, so you can stop and continue. A YAML editor is there for edits by hand. Record commands (such as "internal clean") with the AC off: while it runs, some remotes send their whole state instead. "Try" replaces the model on the device; send the original model from "Model & pairing" to go back. The maker and the remote name the saved folder, so each needs a letter or a digit. A capture lasts two minutes at a time and the tab renews it while it is open, so a capture left behind by a closed app ends soon. |
| Log & diagnostics | The device's log (pairing codes are masked; save, copy or clear it), the device and Matter status, and the actions reboot, reset the AC state, remove the Matter registration and erase everything. Each asks for confirmation first; after the ones that restart the board, the app connects again by itself. |

The app never needs the command line for these, but `irdef device` keeps working. The port is held by one program at a time: close the app (or press "Disconnect") before using `irdef device` or `tools\build.ps1 monitor`.

## Building the app

The app (`app/`) is a Tauri 2 shell around a Next.js front end that is exported as static files. Needed: Rust (stable), Node.js 20 or later with npm, and on Windows the Visual Studio C++ build tools (the C++ core is compiled by the `irdef-lib` crate) and the WebView2 runtime.

The commands below are written one per line, so they work in Windows PowerShell 5.1, PowerShell 7 and a POSIX shell alike (`&&` is not available in PowerShell 5.1; if you use PowerShell 7 or a POSIX shell you may join lines with it). Start at the repository root. The `tools\*.ps1` scripts are PowerShell scripts.

1. Install the front-end packages from `package-lock.json`:

   ```powershell
   cd app
   npm ci
   cd ..
   ```

2. Compile the firmware and bundle it for the app. `tools\bundle_firmware.ps1` copies the four images (`bootloader.bin`, `partitions.bin`, `boot_app0.bin`, `app.bin`) and a `manifest.json` (firmware version and flash offsets) to `app/src-tauri/firmware/`, which the app ships. Run it before building the app; it stops with a message when the build output is missing.

   ```powershell
   tools\build.ps1 compile
   tools\bundle_firmware.ps1
   ```

3. Build the app:

   ```powershell
   cd app
   npm run tauri build -- --debug
   ```

   This runs `npm run build` first and makes a debug app and, on Windows, an NSIS installer under `target/debug/bundle/`. Drop `--debug` for a release build. On macOS pass `--bundles app,dmg`.

Other commands (from `app/` unless noted):

| Command | What it does |
|---|---|
| `npm run tauri dev` | Runs the app with a live-reloading front end. |
| `npm run build` | Exports the screens to `app/out/` (the Tauri build needs this folder). |
| `npm run typecheck` | Type-checks the screens. |
| `npm run check:i18n` | Checks that `src/i18n/ja.json` and `en.json` have the same keys, that every key the screens use exists, and that no key is unused. |
| `cargo test --workspace` (repository root) | Runs the tests of the library, the CLI and the app's Rust side (the device worker is tested against a fake port; no serial port is opened). |

Notes:

- The app's Rust crate (`app/src-tauri`, package `ir-ac-remote-app`) is a member of the Cargo workspace, so `cargo build -p ir-ac-remote-app` also works; a release or installer build still goes through `npm run tauri build`.
- `app/src-tauri/firmware/` is filled by `tools\bundle_firmware.ps1` and only its README is committed. Without it the app still builds, but its "Flash" tab has no firmware to write. The tab writes with `espflash` (used as a library).
- Settings (the language and the model folders you added) are stored in `settings.json` in the app's data folder. Pairing codes are never written to the log, the settings or the clipboard.

## Things to know

- The room temperature shown in Apple Home is a fixed 25 °C by default. Once you register a thermometer, it shows that thermometer's value.
- Apple Home shows the device as an uncertified accessory. This is expected.
- Flashing with "First-time write" erases the Matter registration and the thermometer registration, and the pairing code is changed. Remove the accessory from Apple Home first (and the device from the thermometer's settings in the Home app), and pair again with the new code afterwards. "Update" keeps the registration and the code, on a board that already runs this firmware.
- Sending the definition of a different model needs the same care as in "Talking to the device": remove the accessory from Apple Home first, otherwise Home keeps the old model's accessory.

## License

The code and documents in this repository are published under the [PolyForm Strict License 1.0.0](LICENSE). In short (the LICENSE text decides): you may use the software only for noncommercial purposes, and you may not distribute it or make changes or new works based on it.

As separate permissions, the author allows you to change the software on your own computer for your own noncommercial use (for example, to fit your air conditioner), without distributing the changed software, and to fork this repository on GitHub, change it and send a pull request in order to contribute (see [CONTRIBUTING.md](CONTRIBUTING.md)). For the firmware that includes IRremoteESP8266 (LGPL-2.1), the author also allows changes for your own use and reverse engineering for debugging such changes. Any other change or distribution needs the author's permission; please open an issue.

The bundled parts keep their own licenses: IRremoteESP8266 (`core/third_party/IRremoteESP8266`, LGPL-2.1), ArduinoJson (`core/third_party/ArduinoJson`, MIT), the M5Stack hardware shapes (`third_party/m5stack-hardware`, MIT) and the Noto Sans JP and Noto Sans Mono fonts (`app/src/styles/fonts`, SIL Open Font License).
