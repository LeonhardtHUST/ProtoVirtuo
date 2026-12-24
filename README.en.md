# ProtoVirtuo

ProtoVirtuo is a free, open-source circuit designer and simulator. Build a circuit on a virtual breadboard, draw its schematic and lay out a PCB on your computer, phone or tablet. You can use the desktop app or work in a browser.

![Four channels on the SDS824X HD in ProtoVirtuo 1.1.0](docs/assets/img/scope-en.webp)

> [LeonhardtHUST/ProtoVirtuo](https://github.com/LeonhardtHUST/ProtoVirtuo) is a fork of [designElectronics](https://github.com/rORrEtboLt/designElectronics) by Nesara Hippla. See [CREDITS.md](CREDITS.md) and [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for attribution and third-party notices.

- New projects start on a SYB-500 breadboard. The simulator follows the physical wiring. Choose **View ▸ Enable Schematic and PCB** to share connections across views.
- Open **File ▸ Examples ▸ Instrument bench** and start the simulation. Double-click the TBS1052B, SDG1032X or UTP1306 to open its front panel. To take a reading, right-click a pin, attach a probe and connect its LEAD socket to an instrument input. Connect the instrument ground for voltage measurements.
- Watch a 555 timer blink an LED, measure voltage or run an Arduino or ESP32 sketch line by line.
- Work offline without an account. Share a design as a single file. New projects use `.pvt` by default. You can still open `.dez` files. ProtoVirtuo is licensed under GPL-3.0-only.

**[▶ Try it in your browser](https://LeonhardtHUST.github.io/ProtoVirtuo/app/)** (works on phones) / [Documentation & screenshots](https://LeonhardtHUST.github.io/ProtoVirtuo/)

[中文说明](README.zh-CN.md) / [中文官网](https://LeonhardtHUST.github.io/ProtoVirtuo/zh/)

## Download

**Version 1.4.0** adds an **MCP** tab to the AI panel for copying manual setup or sending a guided prompt that temporarily enables MCP for the active chat. It also fixes AI assistant launch failures on Windows when Claude Code or Codex is installed by pnpm or npm. See the [MCP guide](docs/MCP.md).

| macOS 11+ (Apple Silicon & Intel) | Windows 10/11 (64-bit) | Linux x86_64 |
| --- | --- | --- |
| [ProtoVirtuo-macOS.zip](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-macOS.zip) | [ProtoVirtuo-Windows-x64.zip](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Windows-x64.zip) | [ProtoVirtuo-Linux-x86_64.tar.gz](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/latest/download/ProtoVirtuo-Linux-x86_64.tar.gz) |

The builds aren't code-signed yet. The first time you launch the app on macOS, right-click it and choose **Open**. On Windows, choose **More info ▸ Run anyway**. See the [release notes](https://github.com/LeonhardtHUST/ProtoVirtuo/releases) for details.

You can also open the [web app](https://LeonhardtHUST.github.io/ProtoVirtuo/app/) on your phone or computer. The native iOS and Android apps aren't in the app stores yet. To build them yourself, follow the [build guide](docs/BUILDING.md).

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

Open **File ▸ Examples** or run `ProtoVirtuo examples/LED_with_battery.dez`.

To build for **iOS and Android**, see [docs/BUILDING.md](docs/BUILDING.md).

### Use it from an AI assistant

On macOS, register ProtoVirtuo with Claude Code using the command below.

```sh
# Claude Code
claude mcp add ProtoVirtuo -- "$PWD/build/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo" --mcp
```

Try asking Claude Code *"Design an ESP32 circuit that blinks an LED on GPIO2, simulate it and save it to ~/blink.pvt."*

The [MCP guide](docs/MCP.md) covers setup for Claude Desktop, Cursor and other clients. The server provides contextual tool tips and eight optional [workflow prompts](skills/).

### Self-test

```sh
./build/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo --selftest   # macOS
./build/ProtoVirtuo --selftest                                        # Linux
.\build\Release\ProtoVirtuo.exe --selftest                                  # Windows
```

The self-test runs without a window. It checks every part definition and exporter, saves and reopens files, and tests connectivity, autorouting and design rules (DRC). Simulation checks include an LED lighting up and a multimeter reading 4.5 V.

## Using it

1. In **Breadboard** view, drag parts from the bin. On a phone, tap **Parts**, then tap a part. Insert the leads into the breadboard and drag from a hole to another hole or pin to add a jumper. Press **Simulate** to run the circuit.
2. Choose **View ▸ Enable Schematic and PCB**. In **Schematic** view, dashed lines show the breadboard connections. Arrange the symbols, then click a dashed line or drag between pins to draw a wire. Ground and power symbols with the same name connect automatically.
3. In **PCB** view, set the board dimensions in the Inspector and arrange the footprints. Press **Autoroute**, then **DRC**. Choose **Export ▸ Gerber** to generate the Gerber files.
4. Choose **File ▸ Save As / Share…** to save a project as `.pvt` or `.dez`. Anyone with ProtoVirtuo can open it on any supported platform.

Open **Help ▸ Keyboard & Touch Shortcuts** to see the shortcuts. To change a shortcut or mouse button assignment, go to **View ▸ Settings**. ProtoVirtuo saves your choices in `config.toml` in the preferences folder.

In the schematic, press `W` to start wiring. Click the start and end points. Wire ends snap to pins. Right-click or press `Esc` to exit.

Tap `Space` or `R` to rotate the selected parts. Press `Shift+Space` to rotate in the opposite direction. Hold `Space` and drag to pan. As in LCEDA Pro, `X` flips horizontally, `Y` flips vertically and `Ctrl+Y` redoes the last undone action. You can also use `Ctrl+Shift+Z` to redo.

Use **Tools ▸ Simulation** to start, stop or restart a simulation and view its details. You can also use the simulation button at the bottom of the window.

### Selecting and batch operations

- In the **Layers** panel, click to select one row, **Ctrl-click** to add or remove individual rows, or **Shift-click** to select a range from the last row you clicked. This works for components, wires, notes and annotations.
- On the **canvas**, **Ctrl-click** selects components and **Shift-click** selects pins by default. Swap the keys in **View ▸ Settings ▸ Selection**. Hold either key to see the current mode in the bar below the canvas. Click again to deselect an item. In **Component selection** mode, clicking a pin selects its parent component. In **Pin selection** mode, you can select individual pins.
- The bar shows **quick actions** and their shortcuts. On narrow screens, shortcut labels shrink or move into tooltips.
  - For components, press Del to **Delete**, Ctrl+G to **Group** or Ctrl+Shift+G to **Ungroup**. Grouping moves all selected parts into one new group. ProtoVirtuo updates the original groups and dissolves any with fewer than two members.
  - For pins, press N (**New net**) to name a net in the Nets panel, J (**Join net**) to choose an existing named net or Del (**Clear names**) to remove the logical net names from the selected pins.

### Named nets, current flow and powered wiring

- **Named nets.** Open the **Nets** tab on the right, press **Pick pins** and select pins on the canvas. Enter a name and press **Create net**. In breadboard-only mode, pins with the same label still need a physical connection. With Schematic and PCB enabled, a shared name connects pins logically even without a wire. Names are case-insensitive and merge with matching GND or VCC symbols. You can rename a net or clear its name. Both `.pvt` and `.dez` files store these names in native format versions 4 and 5.
- **Breadboard auto-wiring.** Choose **Auto-wire** on the breadboard toolbar or **Routing ▸ Auto-wire breadboard**. ProtoVirtuo adds right-angle jumpers for missing connections, colours them by net and routes them around parts, pins and existing wires. Running it again replaces the previous automatic routes and keeps your hand-drawn wires.
- **Return-path analysis.** During simulation, select a net in the **Nets** tab and turn on **Return path** or press **Flow** on the toolbar. Highlighted wires show the paths to GND. Moving dots show the direction of current. The branch carrying the most current appears thicker and shows its current value. The status bar identifies this branch and shows the total return current. Within a net, current splits among parallel paths according to wire length.
- **Powered wiring.** Press **Live** on the toolbar or choose **Tools ▸ Simulation ▸ Powered wiring** to keep the simulation running while you edit. As you wire the circuit, move parts or flip a switch, voltages, LED brightness and return-path highlights update about five times a second. The status area still flags short circuits and overloads.

### Virtual electrical connections

On the desktop, search for VEP and place a terminal or a common-return two-port network. The first wire you draw from a VEP pin follows your pointer. Connect the signal and return pins, then open **Tools ▸ Virtual electrical ports** to find the port ID and readings.

![A 50 ohm source supplies 50 mA to a load at 2.5 V. The two-port network is open.](docs/assets/img/vep.webp)

Use [MCP](docs/MCP.md#virtual-electrical-ports) to step one circuit or follow the [Python SDK example](sdk/vep/README.md) to connect two projects. The gateway supports Unix sockets, loopback TCP and HTTP(S) streams. When you reopen a project, its ports stay open until you reconnect them. They have no PCB footprint or BOM entry. The [VEP/1 manual](docs/VIRTUAL_ELECTRICAL_PROTOCOL.md) covers the electrical model, timing, message formats and recovery.

## All features

On desktop and mobile, you can take a design from breadboard to schematic to PCB and export Gerber files for fabrication.

Both `.pvt` and `.dez` files store the design and its part definitions as plain JSON. Share it by email, chat, AirDrop or USB drive. Recipients can open it offline in ProtoVirtuo without a server, an account or a separate parts download.

The core app uses C++17 and depends only on SDL3 and SDL3_ttf.

| Area | What you get |
| --- | --- |
| **Three linked views** | Breadboard, Schematic and PCB. Each part has a position in every view; a connection made in any view shows up in the others as a dashed *ratsnest* line until you wire it there too. |
| **Breadboard** | Half+, full+ and mini breadboards with real bus strips and power rails, plus the [**SYB-500**](docs/SYB-500.md) with four vertical tiles, 15/20/15 side rails, four independent 25-hole distribution buses and four spring clips. Part legs snap into holes; holes in use light up green. Moving a breadboard carries the parts plugged into it. |
| **Wiring** | Drag from a pin or hole to draw a wire. Drag the wire to move it. Double-click or middle-click a segment to add a bend, then drag the bend to adjust it. Double-click a bend to remove it. Green ends indicate a connection and red ends indicate a loose wire. Breadboards show wire colours and schematics show junction dots. Click a ratsnest line to turn it into a wire or trace. New wires follow right-angle paths around parts and reroute when you move a part. Choose **Routing ▸ Tidy Wires** (T) to tidy the entire design. |
| **PCB** | Board outline with size in mm, single or double-sided, two copper layers, vias and mounting holes. A grid A* **autorouter** with right-angle traces, clearances and vias. **DRC** checks clearance, parts off the board and overlapping footprints. |
| **Simulator** | Real-time transient simulation (1 ms steps). Capacitors charge, 555 timers blink LEDs, logic gates, flip-flops, counters (4017, 74HC393) and shift registers (74HC595) clock, op-amps amplify, comparators switch, regulators regulate, relays click, 7-segment displays light up. Multimeters read volts/amps, pushbuttons respond to presses. Overloaded parts *smoke*, with an explanation. Dev boards (Raspberry Pi, ESP32, Pico, Arduino…) supply their power rails and run the Arduino sketch you give them (see *Program boards*) or drive pins you configure (`GPIO2=BLINK:500`, `D9=PWM:30`). Raspberry Pi Linux/Python programs aren't simulated yet. |
| **Parts library** | A broad, searchable library of common boards, chips, modules, sensors and displays. **Boards:** Raspberry Pi 5, 4 Model B, 3 Model B/B+ and Zero/Zero 2 W (real 40-pin GPIO header), Raspberry Pi Pico/Pico W/Pico 2; Arduino Uno, Uno R4 Minima/WiFi, Leonardo, Mega 2560, Due, Nano, Nano Every, Nano 33 IoT, Nano 33 BLE, Nano ESP32, Nano RP2040 Connect, Micro, Pro Mini, Pro Micro, MKR WiFi 1010; ESP32 DevKitC/DevKit V1/S3/C3 SuperMini, ESP32-CAM, ESP8266 NodeMCU, Wemos D1 Mini; STM32 Blue Pill/Black Pill, Teensy 4.0, Seeed XIAO, Adafruit Feather. **Chips:** ATmega328P, ATtiny85/84, PIC; 74HC00/02/03/04/08/10/11/14/20/32/86/125/74/138/165/245/393/595/4051, CD4001/4011/4013/4017/40192/4066/4069/4070/4071/4081/4093/4511; LM358/324/741, TL072, NE5532, HG5532, MCP6002, LM393/339, NE555/556, LM386, TL431, PC817, 4N35, MAX232; ULN2003/2803, L293D, TIP120, IRF540N; LM317, AMS1117, 78L05, 7805; EEPROM, RTC, ADC, I/O expanders, MAX7219, CH340G. **Modules:** L298N, A4988, DRV8825, relay, LM2596, MT3608, TP4056. **Sensors:** LM35, TMP36, DS18B20, DHT11/22, MAX6675 thermocouple, HC-SR04, PIR, MPU-6050, BMP/BME280, VL53L0X, soil moisture, MQ-2, joystick, Hall, IR, sound, HC-05, RC522, NEO-6M, nRF24L01, ADS1115, DS3231. **Displays:** 7-segment (CC/CA), RGB LED, SSD1306 OLED (shows what a sketch draws), LCD 16×2, TM1637, MAX7219 matrix, WS2812B, ST7735. Plus the basics: resistors, LEDs, capacitors, diodes, transistors, switches, batteries, breadboards, headers, and a generic DIP IC with any pin count. |
| **Custom parts** | Make your own components: import a `.dezpart` model (name, datasheet, pins, silkscreen, schematic symbol, drawing, simulation model) or a short datasheet block, and it joins the parts bin under **Custom** for every project. AI assistants can do the same over MCP (`import_part_model`, `export_part_model`, `list_part_models`). See [docs/PART_MODELS.md](docs/PART_MODELS.md). |
| **Export** | Gerber RS-274X + Excellon drill (zipped, ready to upload to a fab), SVG and PNG of any view, Bill of Materials (CSV), XML netlist, SPICE netlist. |
| **Editing** | Undo/redo, copy/cut/paste (clipboard is JSON, so you can paste between windows or apps), duplicate, rotate, flip, z-order, rubber-band selection, notes, snap-to-grid, keyboard nudging. |
| **Mobile-friendly** | On narrow screens, the parts bin and inspector slide in from the side and the toolbar grows larger. The layout respects safe areas. Pan with one finger, pinch with two fingers to zoom and long-press to open a context menu. Continuous autosave protects your work if the OS closes the app. |
| **Stack** | Open the tab next to Parts or the drawer on a phone to change the stacking order. Move components up or down, group them on one level or ungroup them. Groups cannot nest. Click to select, double-click to zoom, hide a part in a specific view or lock it. Badges show unrouted connections, missing simulation models, damaged parts and live LED brightness. |
| **Version history** | Every save creates a local version with a summary of the changes ("R1 resistance 220Ω → 330Ω / Added LED2"). Open **File ▸ Version History** to restore a version or open a copy. This works offline on every platform. |
| **GitHub sync (optional)** | On desktop, connect GitHub and choose **File ▸ Commit to GitHub** to save the design to a private repository you own. Give each design its own folder or repository. You can commit on every save and restore older commits from Version History on any device. Sync uses the system's libcurl. |
| **Program boards** | Each microcontroller board can store an Arduino sketch. The built-in interpreter supports pin operations, `analogRead`, `delay`/`millis`, `Serial`, `shiftOut` and ESP32 `ledc`, among others. During simulation, follow the highlighted line and read output in the Serial Monitor. Upload the sketch to a physical board with arduino-cli or Arduino IDE 2. |
| **Videos & GIFs** | **File ▸ Export ▸ Video or GIF** records the running circuit for Instagram Reels / YouTube Shorts / TikTok (9:16), Instagram posts (4:5), square (1:1) and YouTube (16:9): MP4 (H.264, bundled public-domain encoder) or animated GIF, optionally touring breadboard → schematic → PCB. |
| **Embed & web** | **File ▸ Embed in a Website** gives you an `<iframe>` for blogs: readers switch views, pan, zoom and run the simulation. The design is packed into the link, so nothing is uploaded. The same app runs in the browser at [LeonhardtHUST.github.io/ProtoVirtuo/app](https://LeonhardtHUST.github.io/ProtoVirtuo/app/) (WebAssembly). |
| **AI tab** | Describe a circuit to Claude Code, Codex, Gemini CLI or a custom command. The assistant places parts on the breadboard, wires them, adds sketches and checks the simulation in your open design. Undo applies to ordinary document edits. File and library changes persist. Available tools depend on your CLI configuration. |
| **AI assistants (MCP)** | Run `ProtoVirtuo --mcp` to let Claude, Cursor or another MCP client search for parts, place them on breadboards, wire them, simulate, autoroute, run DRC and export Gerbers. The server connects to the open window so you can see the edits. If the app is closed, it works on a separate design in memory. The stdio connection works offline. See [docs/MCP.md](docs/MCP.md). |
| **Desktop niceties** | Menus, shortcuts, tooltips, trackpad pinch/scroll, drag-and-drop of `.pvt` and `.dez` files onto the window, file associations (macOS, Linux). |

## Measurement and analysis in 1.1.0

Open **File ▸ Examples ▸ SDS824X HD** and start the simulation. Double-click the scope to compare a sine wave, a square wave, the supply voltage and the output of a voltage divider. The [four-channel scope](docs/SDS824X-HD.md) also supports serial triggering and UART, I²C, SPI, CAN and LIN decoding.

Use the specification editor to check whether component tolerances can push a reading outside your limits. For offline transient, AC or DC analysis, see the [ngspice guide](docs/NGSPICE.md).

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

One way to contribute is to add a part. Write a generator in `src/partlib.cpp` with three small vector drawings and the pin positions. Register it in `generators()` and `partLibrary()`. Run `--selftest` before opening a pull request.

Read [CONTRIBUTING.md](CONTRIBUTING.md) for details. Contributors sign a short [CLA](CLA.md) on their first pull request.

## Brand and compatibility status

- The app, platform launchers and documentation use **ProtoVirtuo**.
- The app still supports `.dez` projects and `.dezpart` files and reads older projects marked `format: designElectronics`. MCP tool names, `DE_*` and `PV_*` environment variables, the user data directory and bridge protocol fields remain compatible. On first launch, the app copies user data from the legacy directory.
- The GitHub repository, Pages site and share links now use `LeonhardtHUST/ProtoVirtuo` and `/ProtoVirtuo/`. All ProtoVirtuo releases use `ProtoVirtuo-*` filenames. Releases from the 0.8.x series keep their original `designElectronics-*` filenames. See [docs/BRAND_RENAME.md](docs/BRAND_RENAME.md).

## License

ProtoVirtuo uses [GPL-3.0-only](LICENSE). The [upstream MIT notice](THIRD_PARTY_NOTICES.md) retains © 2026 Nesara Hippla. Video encoding uses
[minih264](https://github.com/lieff/minih264) and [minimp4](https://github.com/lieff/minimp4)
(public domain, CC0; see [third_party](third_party)).

### Fonts

Both fonts ship alongside the executable in `assets/fonts/`, together with their SIL Open Font License 1.1 texts.

| Font | Used for | Author / source | Licence |
|---|---|---|---|
| **Sarasa Gothic SC** 1.0.43 (subset) | UI and canvas text, including Latin and about 6,700 common Chinese characters for notes and labels | © 2015-2025 Renzhi Li (Belleve Invis), [be5invis/Sarasa-Gothic](https://github.com/be5invis/Sarasa-Gothic) | [OFL-SarasaGothic.txt](assets/fonts/OFL-SarasaGothic.txt) |
| **JetBrains Maple Mono** 1.2304.79 (subset) | code editor, terminal, serial monitor | © 2025 Space Time, [SpaceTimee/Fusion-JetBrainsMapleMono](https://github.com/SpaceTimee/Fusion-JetBrainsMapleMono); built on [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) © 2020 The JetBrains Mono Project Authors and [Maple Mono](https://github.com/subframe7536/maple-font) © 2022 The Maple Mono Project Authors | [OFL-JetBrainsMapleMono.txt](assets/fonts/OFL-JetBrainsMapleMono.txt) |

The original fonts contain about 21,000 Chinese characters each and would add 40 MB to every download. ProtoVirtuo uses only a few thousand. The `tools/subset_fonts.py` script builds smaller versions with Latin, Greek, punctuation, arrows, box drawing, kana and every character in `i18n/*.json` and the C++ sources. It preserves glyph outlines and hinting.

On desktop, system fonts such as Microsoft YaHei, PingFang or Noto CJK supply missing characters, including traditional Chinese characters and rare names. The web build has no system font fallback. Build it with `--set gbk` for broader coverage.

## Licence for author-owned contributions

Original software and associated materials owned by LeonhardtHUST adopt [LyPL-NA v1](LICENSE-LyPL.md); see [NOTICE-LyPL.md](NOTICE-LyPL.md) for scope and separately licensed material. The [existing GPLv3 licence](LICENSE) remains applicable where required for the combined distribution; upstream and third-party licences and earlier grants are unchanged.
