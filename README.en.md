<p align="center"><img src="docs/assets/video/555-blinker.gif" width="720" alt="A 555 timer blinking an LED on a virtual breadboard in the ProtoVirtuo simulator"></p>

# ProtoVirtuo

**A free breadboard, schematic and PCB designer that runs on your phone.** It also runs in any browser and on your laptop.

> This repository is the [LeonhardtHUST/ProtoVirtuo](https://github.com/LeonhardtHUST/ProtoVirtuo) fork of the [upstream/original project](https://github.com/rORrEtboLt/designElectronics). The original author is Nesara Hippla; see [CREDITS.md](CREDITS.md) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for attribution and third-party notices.

> The product display name, repository path and GitHub Pages URL are now **ProtoVirtuo** (`https://LeonhardtHUST.github.io/ProtoVirtuo/`). Release assets use the **ProtoVirtuo-*** filenames; older `designElectronics-*` releases remain as history and the code keeps legacy `.dez`/format compatibility. See [docs/BRAND_RENAME.md](docs/BRAND_RENAME.md) for the migration record.

- **Physical wiring by default.** New projects start on the SYB-500. Enable schematic and PCB views from the View menu to share connections across views.
- **Instrument bench.** Open File → Examples → Instrument bench and start simulation. Double-click the TBS1052B, SDG1032X or UTP1306 to operate its front panel. Right-click a pin to attach a probe and wire its LEAD socket to an input.
- **Live simulation.** 555s blink, LEDs glow and meters read volts. Arduino and ESP32 sketches run line by line.
- **Free, offline, no account.** A design is one `.dez` file you can share anywhere. MIT licensed.

**[▶ Try it in your browser](https://LeonhardtHUST.github.io/ProtoVirtuo/app/)** (works on phones) · [Documentation & screenshots](https://LeonhardtHUST.github.io/ProtoVirtuo/)

[中文说明](README.zh-CN.md) · [中文官网](https://LeonhardtHUST.github.io/ProtoVirtuo/zh/)

## Download

| macOS 11+ (Apple Silicon & Intel) | Windows 10/11 (64-bit) | Linux x86_64 |
| --- | --- | --- |
| [ProtoVirtuo-macOS.zip](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-macOS.zip) | [ProtoVirtuo-Windows-x64.zip](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Windows-x64.zip) | [ProtoVirtuo-Linux-x86_64.tar.gz](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Linux-x86_64.tar.gz) |

The builds aren't code-signed yet: on macOS right-click the app ▸ **Open** the first time; on Windows choose **More info ▸ Run anyway**. See the [release notes](https://github.com/LeonhardtHUST/ProtoVirtuo/releases) for details.

Or open the [web app](https://LeonhardtHUST.github.io/ProtoVirtuo/app/) on any device, including phones. Native iOS and Android builds aren't in the app stores yet. You can build them yourself ([docs/BUILDING.md](docs/BUILDING.md)).

## Build & run (desktop)

You need CMake ≥ 3.20, a C++17 compiler, and SDL3 + SDL3_ttf.

```sh
# macOS
brew install cmake sdl3 sdl3_ttf
# Debian/Ubuntu (24.10+) — or build SDL from source, see docs/BUILDING.md
sudo apt install cmake libsdl3-dev libsdl3-ttf-dev

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel

# macOS
open build/ProtoVirtuo.app
# Linux
./build/ProtoVirtuo
# Windows (PowerShell)
.\build\Release\ProtoVirtuo.exe
```

Open an example: `File ▸ Examples`, or `designElectronics examples/LED_with_battery.dez`.

To build for **iOS and Android**, see [docs/BUILDING.md](docs/BUILDING.md).

### Use it from an AI assistant

```sh
# Claude Code
claude mcp add ProtoVirtuo -- "$PWD/build/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo" --mcp
```

Then ask: *"Design an ESP32 circuit that blinks an LED on GPIO2, simulate it and save it to ~/blink.dez."*
Setup for Claude Desktop, Cursor and other clients is in [docs/MCP.md](docs/MCP.md).

### Self-test

```sh
./build/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo --selftest   # macOS
./build/ProtoVirtuo --selftest                                        # Linux
.\build\Release\ProtoVirtuo.exe --selftest                                  # Windows
```

This runs headless checks over the whole model: every part definition, file
round-trips, connectivity, simulation (LEDs light, the multimeter reads 4.5 V),
autorouting, DRC and every exporter.

## Using it

1. **Breadboard view** — drag parts from the bin (on a phone, tap **Parts** and
   then a part). Push their legs into the breadboard. Drag from a hole to
   another hole or pin to add jumper wires. Press **Simulate** to try it out.
2. **Schematic view** — your breadboard connections appear as dashed lines.
   Arrange the symbols, then click each dashed line (or drag pin to pin) to draw
   the wires. Add ground and power symbols; symbols with the same name connect.
3. **PCB view** — size the board in the Inspector, arrange the footprints,
   press **Autoroute**, then **DRC**. Export Gerbers from **Export ▸ Gerber**.
4. **Share** — **Save / Share** writes a `.dez` file. Anyone with
   ProtoVirtuo can open it on any platform.

Keyboard shortcuts are listed under **Help ▸ Keyboard & Touch Shortcuts**. Every one of them,
and what each mouse button does, can be changed in **View ▸ Settings** — the choice is stored in
`config.toml` in the preferences folder, so it survives a restart.

In the schematic, `W` enters wire mode: click the start and end points, with pin snapping. Right-click or `Esc` exits. Tap `Space` to rotate selected parts (`Shift+Space` reverses); `R` also rotates; hold `Space` and drag to pan. Common shortcuts follow LCEDA Pro: `X` flips horizontally, `Y` flips vertically, and `Ctrl+Y` redoes (`Ctrl+Shift+Z` still works). Every binding can be changed in Settings.

**Tools ▸ Simulation** groups start/stop, restart and simulation details. The bottom simulation button remains available.

### Selecting and batch operations

- **Lists** (Layers panel): a plain click selects that row; **Ctrl-click** toggles rows and **Shift-click** selects a range from the last click. This works for components, wires, notes and annotations.
- **Canvas**: by default **Ctrl-click selects components and Shift-click selects pins**; swap them in **Tools ▸ Settings ▸ Selection**. While the modifier is held, the bar at the bottom of the canvas names the mode (**Component selection** / **Pin selection**). Clicking adds or removes an item; in component mode a pin click selects its parent part, and vice versa.
- **Quick actions in the bar** (each button shows its shortcut; on narrow screens the shortcut chips shrink or move into the tooltip):
  - Components: **Delete** (Del), **Group** (Ctrl+G), **Ungroup** (Ctrl+Shift+G). Grouping a mixed selection pulls those parts out of their old groups and makes one new group; old groups are tidied up and dissolved when fewer than two members remain.
  - Pins: **New net** (N, jumps to the Nets panel to name them), **Join net** (J, pick an existing named net), **Clear names** (Del, drop the logical net names from the pins).

### Named nets, current flow and powered wiring

- **Named nets** — the **Nets** tab on the right lists the design's nets. Press **Pick pins**, click pins on the canvas, type a name and press **Create net**: those pins are connected even without a wire. Existing nets can be renamed or have their name cleared. Names are case-insensitive, merge with GND/VCC symbols of the same name, and travel in the `.dez` file (format version 4).
- **Breadboard auto-wiring** — **Auto-wire** in the breadboard toolbar (or **Routing ▸ Auto-wire breadboard**) lays out right-angle jumpers for every connection the view is still missing, coloured per net and routed around parts, pins and existing wires. Hand-drawn wires stay; wires from a previous run are re-laid.
- **Return-path analysis** — while simulating, select a net in the **Nets** tab and turn on **Return path** (or the **Flow** toolbar button). The canvas glows the current along every wire on its way to GND, with dots moving in the direction of flow; the biggest branch is thicker and carries a current badge, and the status pills show the total return current and the largest branch. Inside a net, current splits over the wires by length, so parallel paths are not all-or-nothing.
- **Powered wiring** — the **Live** toolbar button (or **Tools ▸ Simulation ▸ Powered wiring**) keeps the simulation running while you edit: wiring, moving parts or flipping a switch updates voltages, glow and the return-path highlight about five times a second, while shorts and overloads still show in the status area.

## All features

An open-source electronics design app for **desktop and mobile**. Build a circuit on a virtual breadboard, draw
the schematic, lay out a PCB and export fab-ready Gerber files — on your laptop
or your phone.

Projects are single **`.dez` files** (plain JSON) that embed every part they
use, so they open in any copy of ProtoVirtuo, **offline, with no server,
account or extra download**. Share them by email, chat, AirDrop or USB stick.

Built in C++17 with **SDL3** and SDL3_ttf. No other dependencies.

| Area | What you get |
| --- | --- |
| **Three linked views** | Breadboard, Schematic and PCB. Each part has a position in every view; a connection made in any view shows up in the others as a dashed *ratsnest* line until you wire it there too. |
| **Breadboard** | Half+, full+ and mini breadboards with real bus strips and power rails, plus the [**SYB-500**](docs/SYB-500.md) with four vertical tiles, 15/20/15 side rails, four independent 25-hole distribution buses and four spring clips. Part legs snap into holes; holes in use light up green. Moving a breadboard carries the parts plugged into it. |
| **Wiring** | Drag from any pin or hole to draw a wire. Drag a wire to bend it; double-click a bend point to remove it. Wire ends show green (connected) or red (loose). Wire colours on the breadboard; junction dots in the schematic. Click a ratsnest line to turn it into a wire or trace. New wires are laid out as **tidy right-angle runs** around the parts, and re-route when you move a part; **Routing ▸ Tidy Wires** (T) tidies a whole design. |
| **PCB** | Board outline with size in mm, single or double-sided, two copper layers, vias and mounting holes. A grid A* **autorouter** with right-angle traces, clearances and vias. **DRC** checks clearance, parts off the board and overlapping footprints. |
| **Simulator** | Real-time transient simulation (1 ms steps). Capacitors charge, 555 timers blink LEDs, logic gates, flip-flops, counters (4017, 74HC393) and shift registers (74HC595) clock, op-amps amplify, comparators switch, regulators regulate, relays click, 7-segment displays light up. Multimeters read volts/amps, pushbuttons respond to presses. Overloaded parts *smoke*, with an explanation. Dev boards (Raspberry Pi, ESP32, Pico, Arduino…) supply their power rails and run the Arduino sketch you give them (see *Program boards*) or drive pins you configure (`GPIO2=BLINK:500`, `D9=PWM:30`). Raspberry Pi Linux/Python programs aren't simulated yet. |
| **Parts library** | A broad, searchable library of common boards, chips, modules, sensors and displays. **Boards:** Raspberry Pi 5, 4 Model B, 3 Model B/B+ and Zero/Zero 2 W (real 40-pin GPIO header), Raspberry Pi Pico/Pico W/Pico 2; Arduino Uno, Uno R4 Minima/WiFi, Leonardo, Mega 2560, Due, Nano, Nano Every, Nano 33 IoT, Nano 33 BLE, Nano ESP32, Nano RP2040 Connect, Micro, Pro Mini, Pro Micro, MKR WiFi 1010; ESP32 DevKitC/DevKit V1/S3/C3 SuperMini, ESP32-CAM, ESP8266 NodeMCU, Wemos D1 Mini; STM32 Blue Pill/Black Pill, Teensy 4.0, Seeed XIAO, Adafruit Feather. **Chips:** ATmega328P, ATtiny85/84, PIC; 74HC00/02/03/04/08/10/11/14/20/32/86/125/74/138/165/245/393/595/4051, CD4001/4011/4013/4017/40192/4066/4069/4070/4071/4081/4093/4511; LM358/324/741, TL072, NE5532, HG5532, MCP6002, LM393/339, NE555/556, LM386, TL431, PC817, 4N35, MAX232; ULN2003/2803, L293D, TIP120, IRF540N; LM317, AMS1117, 78L05, 7805; EEPROM, RTC, ADC, I/O expanders, MAX7219, CH340G. **Modules:** L298N, A4988, DRV8825, relay, LM2596, MT3608, TP4056. **Sensors:** LM35, TMP36, DS18B20, DHT11/22, MAX6675 thermocouple, HC-SR04, PIR, MPU-6050, BMP/BME280, VL53L0X, soil moisture, MQ-2, joystick, Hall, IR, sound, HC-05, RC522, NEO-6M, nRF24L01, ADS1115, DS3231. **Displays:** 7-segment (CC/CA), RGB LED, SSD1306 OLED (shows what a sketch draws), LCD 16×2, TM1637, MAX7219 matrix, WS2812B, ST7735. Plus the basics: resistors, LEDs, capacitors, diodes, transistors, switches, batteries, breadboards, headers, and a generic DIP IC with any pin count. |
| **Custom parts** | Make your own components: import a `.dezpart` model (name, datasheet, pins, silkscreen, schematic symbol, drawing, simulation model) or a short datasheet block, and it joins the parts bin under **Custom** for every project. AI assistants can do the same over MCP (`import_part_model`, `export_part_model`, `list_part_models`). See [docs/PART_MODELS.md](docs/PART_MODELS.md). |
| **Export** | Gerber RS-274X + Excellon drill (zipped, ready to upload to a fab), SVG and PNG of any view, Bill of Materials (CSV), XML netlist, SPICE netlist. |
| **Editing** | Undo/redo, copy/cut/paste (clipboard is JSON, so you can paste between windows or apps), duplicate, rotate, flip, z-order, rubber-band selection, notes, snap-to-grid, keyboard nudging. |
| **Mobile-friendly** | Adaptive layout: on narrow screens the parts bin and inspector become slide-over drawers and the toolbar grows larger. One finger pans, two fingers pinch-zoom, long-press opens context menus. Respects safe areas. Autosaves continuously, so nothing is lost if the OS kills the app. |
| **Stack** | A Photoshop-style stack of components (tab next to Parts; a drawer on phones): move a component up or down, group selected parts so they share one level, ungroup them again, click to select, double-click to zoom, hide parts per view, lock them. Groups never nest. Badges flag unrouted connections, parts without a simulation model, damaged parts and live LED brightness. |
| **Version history** | Every save keeps a version on your device, with a summary of what changed ("R1 resistance 220Ω → 330Ω · Added LED2"). **File ▸ Version History** lets you restore any version or open it as a copy — offline, on every platform. |
| **GitHub sync (optional)** | Connect GitHub and **File ▸ Commit to GitHub** commits the design to a private repository you own (each design in its own folder, or its own repo), optionally on every save. Older commits show up in Version History and can be restored from any device. Desktop builds; uses the system's libcurl. |
| **Program boards** | Each microcontroller board can hold an **Arduino sketch** that runs in the simulator (built-in interpreter: pins, `analogRead`, `delay`/`millis`, `Serial`, `shiftOut`, ESP32 `ledc`…) with the executing line highlighted and a Serial Monitor, and uploads to the real board via arduino-cli / Arduino IDE 2. |
| **Videos & GIFs** | **File ▸ Export ▸ Video or GIF** records the running circuit for Instagram Reels / YouTube Shorts / TikTok (9:16), Instagram posts (4:5), square (1:1) and YouTube (16:9): MP4 (H.264, bundled public-domain encoder) or animated GIF, optionally touring breadboard → schematic → PCB. |
| **Embed & web** | **File ▸ Embed in a Website** gives you an `<iframe>` for blogs: readers switch views, pan, zoom and run the simulation. The design is packed into the link, so nothing is uploaded. The same app runs in the browser at [LeonhardtHUST.github.io/ProtoVirtuo/app](https://LeonhardtHUST.github.io/ProtoVirtuo/app/) (WebAssembly). |
| **AI tab** | Describe a circuit in plain language and the AI tool you already have — **Claude Code** (or Codex / Gemini CLI, or any custom command) — builds it live in the open design: parts, breadboard placement, wiring, sketches and a simulation check. Every change is undoable; the agent may only use ProtoVirtuo's tools and connects over 127.0.0.1 with a one-time token. |
| **AI assistants (MCP)** | Run `ProtoVirtuo --mcp` and Claude, Cursor or any MCP client can design for you: search parts, add and wire them, plug them into breadboards, simulate, autoroute, run DRC and export Gerbers. It attaches to the window you have open, so the work lands in the design on your screen. Works offline over stdio. See [docs/MCP.md](docs/MCP.md). |
| **Desktop niceties** | Menus, shortcuts, tooltips, trackpad pinch/scroll, drag-and-drop of `.dez` files onto the window, file associations (macOS, Linux). |

## What's new in 0.8

- Optional desktop ngspice precision analysis with `.tran`, `.ac` and `.dc` CLI modes; the built-in real-time simulator remains the default.
- Expanded SPICE netlist export, runtime library loading, CSV output and cross-check tooling.
- Colour-code and component-marking tools for resistors and capacitors.

See [docs/NGSPICE.md](docs/NGSPICE.md) for ngspice setup and limitations.

## Project layout

```
src/
  main.cpp       SDL3 main callbacks, CLI (--selftest, --screenshot, …)
  app.*          application state, file I/O, undo, editing commands
  canvas.cpp     view rendering and pointer/touch interaction
  panels.cpp     top bar, menus, parts bin, inspector, toolbar
  ui.*           small immediate-mode UI toolkit
  gfx.*          anti-aliased 2D drawing + cached text on SDL_Renderer
  partlib.*      part definitions and the built-in library
  doc.*          document model, .dez format, connectivity / ratsnest
  router.cpp     PCB autorouter        drc.cpp     design rules check
  tidy.cpp       tidy right-angle wiring
  sim.cpp        simulator             export.cpp  Gerber/SVG/BOM/netlist/SPICE
  examples.cpp   built-in example projects
  mcp.cpp        MCP server for AI assistants (--mcp)
  logo.cpp       the logo, a flat blue LED on a navy disc (top bar, window icon, --export-logo)
  history.cpp    local version history + GitHub REST client
  app_history.cpp Version History / Commit / GitHub Account screens
  json.*         tiny JSON parser/writer
assets/fonts/    Sarasa Gothic SC + JetBrains Maple Mono (SIL OFL)
assets/icon/     logo (SVG) and app icon PNGs
platform/        Info.plist (macOS/iOS), Linux .desktop + MIME, Android notes
examples/        example .dez projects
docs/            file format spec, build guide, MCP guide
tests/           MCP smoke test, GitHub sync test (local mock API)
```

## Contributing

Parts are the easiest way to contribute: add a generator in `src/partlib.cpp`
(three small vector drawings + pin positions) and register it in
`generators()` and `partLibrary()`. Run `--selftest` before sending a PR.
See [CONTRIBUTING.md](CONTRIBUTING.md); contributors sign a short
[CLA](CLA.md) on their first pull request.

## Brand and compatibility status

- User-visible name: **ProtoVirtuo** (app UI, platform launchers and documentation in this slice).
- Unchanged on purpose: `.dez` / `.dezpart` extensions, reading legacy `format: designElectronics` projects, MCP tool names, `DE_*` / `PV_*` environment variables, the user data directory (copied from the legacy root on first start) and bridge protocol fields.
- Migrated: the GitHub repository name and Pages/share URLs (`LeonhardtHUST/ProtoVirtuo`, `/ProtoVirtuo/`) and every ProtoVirtuo release's asset filenames (`ProtoVirtuo-*`; pre-rename 0.8.x history keeps `designElectronics-*`). See [docs/BRAND_RENAME.md](docs/BRAND_RENAME.md).

## License

Code: MIT, © 2026 Nesara Hippla (see [LICENSE](LICENSE)). Video encoding uses
[minih264](https://github.com/lieff/minih264) and [minimp4](https://github.com/lieff/minimp4)
(public domain, CC0; see [third_party](third_party)).

### Fonts

Both bundled fonts are under the SIL Open Font License 1.1 and ship next to the
binary in `assets/fonts/` (their licence texts are there too):

| Font | Used for | Author / source | Licence |
|---|---|---|---|
| **Sarasa Gothic SC** 1.0.43 (subset) | UI and canvas text — Latin plus ~6 700 everyday hanzi, so Chinese notes and labels render without falling back | © 2015-2025 Renzhi Li (Belleve Invis), [be5invis/Sarasa-Gothic](https://github.com/be5invis/Sarasa-Gothic) | [OFL-SarasaGothic.txt](assets/fonts/OFL-SarasaGothic.txt) |
| **JetBrains Maple Mono** 1.2304.79 (subset) | code editor, terminal, serial monitor | © 2025 Space Time, [SpaceTimee/Fusion-JetBrainsMapleMono](https://github.com/SpaceTimee/Fusion-JetBrainsMapleMono); built on [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) © 2020 The JetBrains Mono Project Authors and [Maple Mono](https://github.com/subframe7536/maple-font) © 2022 The Maple Mono Project Authors | [OFL-JetBrainsMapleMono.txt](assets/fonts/OFL-JetBrainsMapleMono.txt) |

The masters carry ~21 000 hanzi each and add 40 MB to every download; the
binary only draws a few thousand. `tools/subset_fonts.py` rebuilds the shipped
files with the characters the app can display (Latin, Greek, punctuation,
arrows, box drawing, kana, and every character in `i18n/*.json` and the C++
sources). Glyph outlines and hinting are untouched, so the text looks the same —
a character outside the subset is drawn by the system font (Microsoft YaHei,
PingFang, Noto CJK), which is why traditional Chinese or a rare name still
renders on the desktop. The web build has no system fonts to fall back on; build
it with `--set gbk` if your users need the wider repertoire.
