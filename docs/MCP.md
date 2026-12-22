# Using ProtoVirtuo from an AI assistant (MCP)

ProtoVirtuo has a built-in [Model Context Protocol](https://modelcontextprotocol.io)
server. An AI assistant (Claude Desktop, Claude Code, Cursor, VS Code Copilot, or
any MCP client) can then work on the design you have open: pick parts, wire them,
plug them into a breadboard, simulate, lay out and route the PCB, check it and
export Gerbers. Whatever it builds appears in the app as it happens.

The built-in tools run locally. The optional VEP gateway is a separate process.

## Attaching to the app you have open

`ProtoVirtuo --mcp` looks for a running app before it does anything else.

1. A window with a design open listens on `127.0.0.1`, on a port it picks, with a
   token generated at startup. It publishes both as one small record per process
   under `<prefs>/agent/instances/<pid>.json`:

   | Platform | Folder |
   | --- | --- |
   | Windows | `%APPDATA%\ProtoVirtuo\ProtoVirtuo\agent\instances` |
   | macOS | `~/Library/Application Support/ProtoVirtuo/ProtoVirtuo/agent/instances` |
   | Linux | `~/.local/share/ProtoVirtuo/ProtoVirtuo/agent/instances` |

   The record is written when the design appears and deleted when the app quits.
2. `--mcp` reads those records, prefers the window you used last, checks the
   handshake, and forwards every tool call to it. `get_design` returns the design
   on your screen, and `add_part` shows up there immediately.
3. With no window running — or a window still sitting on the welcome screen, where
   no design exists yet — the server keeps its own design in memory instead.
   `get_design` then says `"standalone": true`, so an assistant can tell the two
   apart. Open the app and the next MCP session attaches; inside one session the
   server still attaches on the first tool call if a window appeared and it has
   not changed its own design yet.
4. `--standalone` never attaches (the server always keeps its own design).
   `--attach` refuses to start unless a window answers.

The in-app AI tab needs none of this: it starts
`ProtoVirtuo --mcp --connect <port> --token <token>` itself and talks to the
same bridge. Its **MCP** tab shows the manual configuration above for other
clients and a guided prompt that sends an active AI chat through the same
temporary, per-run MCP setup without changing the CLI's global configuration.

## Setup

First build the app (see the [README](../README.md)). The server is the app
binary itself:

| Platform | Binary |
| --- | --- |
| macOS | `/path/to/ProtoVirtuo.app/Contents/MacOS/ProtoVirtuo` |
| Linux / Windows | `/path/to/ProtoVirtuo` (`ProtoVirtuo.exe`) |

### Claude Code

```sh
claude mcp add ProtoVirtuo -- /path/to/ProtoVirtuo --mcp
```

### Claude Desktop, Cursor, VS Code and other clients

Add this to the client's MCP configuration (for Claude Desktop:
*Settings ▸ Developer ▸ Edit Config*):

```json
{
  "mcpServers": {
    "ProtoVirtuo": {
      "command": "/path/to/ProtoVirtuo",
      "args": ["--mcp"]
    }
  }
}
```

Then ask things like:

* "Design an ESP32 circuit that blinks a red LED on GPIO2 on a breadboard, simulate it and save it to ~/blink.dez."
* "Open ~/blink.dez, make a 50×40 mm PCB for it, autoroute it, run DRC and export Gerbers."
* "Build a 555 astable that blinks at about 2 Hz and check the frequency in simulation."

## Capability discovery

At initialization the server identifies the session and summarizes tool choices.
Clients that only show tool descriptions can also find related operations there.
After a call, the server may append one short text block with a suggestion based
on the result. For example, a simulation snapshot can point to `measure` for
timing. Each distinct suggestion appears once until a successful MCP project
replacement or a fresh session. The first text block and `structuredContent`
retain the machine-readable payload. Keep image blocks when displaying `look`.
Set `PV_MCP_HINTS=0` on the server to suppress the additional text blocks.

To identify a project, call `get_design {"summary":true}` for the target,
part identities, wire count and spec count. Use `get_design {}` directly when
you need properties, code, wiring, nets or routing. Successful JSON text now
uses compact formatting. Parse it or use `structuredContent` once.

The default catalog includes output schemas. If your client only needs input
schemas, set `PV_MCP_CATALOG=inputs` in the server environment and restart
the server. This omits only the optional `outputSchema` field from `tools/list`.
Tool names, descriptions, input schemas, annotations and execution stay intact.
Leave the variable unset for output validation. Clients that already discard
output schemas may see no model context savings from this switch.

For a complete workflow, use `prompts/list` and `prompts/get`. The eight
[skill files](../skills/) ship inside the binary. Each accepts an optional
string argument named `task`. Requesting a template has no design side effects.
See the [discovery guide](AGENT_DISCOVERY.md) for selection rules and examples.

## Virtual electrical ports

Use the `vep` tool for external signals. It owns one transient clock per document and works with standalone or attached MCP. The desktop shows the most recent solution under **Tools ▸ Virtual electrical ports**. Use the [VEP gateway](../sdk/vep/README.md) for Unix sockets, TCP, HTTP(S) streams, replay or a delayed bidirectional connection between two projects. The MCP tool itself never opens a network listener.

Place `vep_terminal` (pins `plus`, `minus`) or `vep_twoport` (pins `plus1`, `plus2`, `com`) with `add_part`. Wire all pins before binding. With a 50 Ω load across terminal 7, send the following **arguments** to successive `vep` calls. Replace 7 with a returned part ID and E with the epoch returned by start.

```jsonl
{"action":"list"}
{"action":"start","step_s":0.000001,"bindings":[{"part":7,"mode":"source","resistance_ohm":50}]}
{"action":"step","epoch":"E","tick":0,"inputs":[{"part":7,"e_V":5}]}
{"action":"pause","epoch":"E"}
{"action":"status"}
{"action":"resume","epoch":"E"}
{"action":"stop","epoch":"E"}
```

The first step should return tick 1, time_s 0.000001 and a sample near 2.5 V and −0.05 A. Positive current flows **into** the virtual part. Use `step_s` from 1e−9 to 0.01 seconds, 1–128 distinct bindings, and the next integer tick from the preceding reply. Provide one input per driven part.

| Mode | Binding | Input per step | Sample |
| --- | --- | --- | --- |
| observe | terminal | omit this part | v_V |
| source | terminal, resistance_ohm | e_V | v_V, i_A |
| line | terminal, resistance_ohm | incident wave a_V | v_V, i_A, outgoing wave b_V |
| twoport | common-return network | y_S in row-major order | v_V, i_A, v2_V, i2_A |

Resistance must be 0.001–1e9 Ω, voltage magnitude at most 1e6 V, and admittance magnitude at most 1000 S. The symmetric part of Y must be positive semidefinite. For example, `[0.02,-0.02,-0.02,0.02]` models 50 Ω between the positive pins. For a line, the driver supplies delayed waves. Optional start field `delay_ticks` (1–1000000) reports the driver's one-way delay for a single line to the UI.

The server returns the **next** tick. Pause holds time fixed. During VEP acquisition, `read_scope` and `bench_status` inspect the current frame. `control_scope` cannot take over the clock. A new `simulate`, `measure` or spec check starts offline with virtual connections open. Saving retains only the parts and wiring. Edits and document replacement invalidate the session.

After an uncertain write, inspect status before taking another step. `VEP_TICK`, `VEP_PAUSED` and invalid inputs do not advance time. `VEP_BUSY` indicates another active clock. `VEP_STALE` requires rediscovery. `VEP_SOLVE` discards the failed solver, including failures caused by floating pins or measuring across unrelated islands. Stop a session you started when finished.

## Instruments and physical wiring

Start with `bench_status {"detail":"summary"}` for labels, nets and acquisition
state. Omit `detail` to include settings and placement. For example, to change a
generator frequency and check the stored value, use the following calls in order.

| Tool | Arguments |
| --- | --- |
| `bench_status` | `{"part":"AWG1","detail":"controls","keys":["hz1","wave1"]}` |
| `set_part_properties` | `{"part":"AWG1","properties":{"hz1":"1kHz"},"summary":true}` |
| `bench_status` | `{"part":"AWG1","keys":["hz1"]}` |

Omit `keys` for all controls on one device. Use `get_part_info` for pin IDs and
property labels before placement. Unknown settings, invalid choices and values
outside the reported bounds fail the entire instrument edit. Bounds can depend on
other settings in the same edit. Use SI units or bare numbers in the reported
unit. Read back the signal to verify the result. The generator stores open-circuit
values, so setting its display load to 50 Ω does not connect a resistor.
See the [instrument audit and token measurements](MCP_INSTRUMENT_AUDIT.md).

| Tool | Example arguments | Effect |
| --- | --- | --- |
| `bench_status` | `{"board":"BB1","hole":"1u15"}` | Read a hole's world coordinates, internal contact group, project net and external pins. Omit both arguments for a device overview. |
| `attach_probe` | `{"part":"R1","pin":"pin0","color":"Blue","rotation":90}` | Place a probe on the selected pin or hole. Use its returned id as `from_part` with `from_pin:"lead"` in `connect`. |
| `set_project_mode` | `{"mode":"breadboard"}` | Simulate physical wiring. Use `multi_view` to enable schematic and PCB views and shared logical connectivity. Stored wiring is preserved. |
| `control_scope` | `{"part":"OSC1","action":"single"}` | Arm a single acquisition. Other actions are `run`, `stop`, `force` and standalone `step`. |
| `read_scope` | `{"part":"OSC1","offset":0,"limit":128}` | Read normalized horizontal positions and channel samples in volts. Use `limit:0` for measurements only. |

For a working example, call `load_example` with `{"name":"Instrument bench"}`.
Set `{"part":"AWG1","properties":{"hz1":"1kHz","vpp1":"4V","enable1":"On"}}`
with `set_part_properties`, then call `control_scope` with
`{"part":"OSC1","action":"run"}`. Poll `read_scope` until `total` is positive.
CH1 should read about 1 kHz and 4 Vpp, CH2 about 2 V DC. A missing
`frequencyHz` means the acquired data did not yield a frequency.

For a single trace use `read_scope {"part":"OSC1","payload":"source","source":"CH1"}`.
For a spectrum without channel arrays use
`read_scope {"part":"OSC1","payload":"analysis","analysis":"FFT","limit":64}`.
The same payload works for measurements, cursors, math and serial decoding.
On the SDS824X HD, `{"part":"OSC1","payload":"analysis","analysis":"Subtract","source":"CH3","second":"CH1","limit":32}`
returns CH3 minus CH1. `Add` and `Multiply` also accept two distinct inputs.
Omitting `payload` retains the full response.

In an attached window, the GUI advances the simulation. Stop the scope before
paging a trace to keep the samples consistent. Each `x` is a fraction of the
ten-division screen. Equal adjacent positions in Peak Detect correspond to a
minimum and maximum. A decrease marks a scan wrap.

Standalone acquisition uses a session clock. Starting an acquisition advances
2.5 screen spans by default, capped at two seconds. Pass `seconds` to request a
different duration up to two seconds. If `budgetLimited` is true, continue with
`step` using the remaining time. Document edits invalidate the standalone
record. The separate `simulate` tool always runs a fresh snapshot.

### Freehand wires

Use `connect` with `style` set to `auto` (the default), `freehand` or `routed`.
The starting pin inherits the style of its most recently connected wire
in the chosen view. The first wire from a bench instrument, test probe,
VEP terminal or VEP two-port pin defaults to freehand. Starting at an ordinary
component and ending at a VEP pin keeps the ordinary component's routing style.
PCB traces always use conventional routing.

For a custom curve, supply one explicit view and intermediate samples in world
mils. The two attached pins determine the exact endpoints. For example, the
following arguments draw a smoothed curve between two pins in a fresh design.

```json
{"from_part":"R1","from_pin":"pin0","to_part":"R2","to_pin":"pin1",
 "views":["breadboard"],"style":"freehand",
 "points":[{"x":300,"y":-350},{"x":650,"y":-450}]}
```

Use `get_design` to find the wire id and style. Call `get_wire`
with `{"wire":12}` to read the point count and full path. Call `set_wire_style` with
`{"wire":12,"style":"routed"}` or `{"wire":12,"style":"freehand"}` to convert it.
A new `points` array redraws a freehand wire. Changes that alter the electrical
connections are rejected.

## Tools

See [resource, bundle, placement and transaction tools](MCP_RESOURCES.md)
for the library, import plans, assembly previews and receipt-based undo.

| Tool | What it does |
| --- | --- |
| `list_parts` | Search the parts library by words and/or category, built-in and custom. |
| `get_part_info` | Pins, properties (with allowed values), datasheet and simulation model of a part type. |
| `list_part_models` / `get_part_model` | List the models in the library (built-in and installed) and read one in full: metadata, pins in every view, buses, drawings and simulation definition. |
| `import_part_model` | Install a model from a `.dezpart` file, a model document, or a datasheet block (`[74HC03]` + `package = DIP-14` + `pins = …`). Validates it, writes it to the user library and registers it. |
| `export_part_model` | Write a model to a `.dezpart` file (or return the JSON inline). Works for built-in parts too, which is the easy way to start a custom one. |
| `delete_part_model` | Remove an installed model. Built-in parts are never deleted. |
| `new_design` / `open_design` / `load_example` / `save_design` | Start, open, load a built-in example, save as `.dez`. Every save (with an optional `message`) is also kept in the app's Version History. |
| `get_design` | Parts (labels, properties, positions), wires, stored logical nets and routing status per view, including which connections are still unrouted. Says whether it is the attached window or a standalone copy. |
| `add_part` | Add a part. Without `x`/`y` (mils) parts fill tidy rows in every view. Returns its pins. |
| `set_part_properties` | Change values, colours, labels, a dev board's `outputs` (e.g. `GPIO2=BLINK:500`) or its program (`properties.code` = an Arduino sketch that runs in the simulator); hide a part in some views or lock it. |
| `move_part` | Move, rotate or flip a part in one view. |
| `place_on_breadboard` | Plug a part in so a given pin sits in a given hole (`a1`…`j30`, rails `tp1`/`tn1`/`bp1`/`bn1`; on the [SYB-500](SYB-500.md) `1a1`…`4j60` for the field holes and `1u1`…`4u50` / `1l1`…`4l50` for the segmented power rows, the leading digit being the tile, plus top buses `P1_1`…`P4_25` and clips `J1R`, `J1B`, `J2R`, `J2B`); reports the hole each pin landed in and what it now connects to, and warns about pins on a power rail, off the board or shorted together. |
| `remove_part` / `remove_wire` | Delete things. |
| `connect` | Connect one pair of pins or an atomic batch of up to 256 pairs on the breadboard by default. Multi-view projects also create a schematic wire. Explicit `views` override these defaults. |
| `tidy_wires` | Route attached wires at right angles in one `view` (default `breadboard`). Existing manual bends are preserved unless you pass `include_manual: true`. |
| `simulate` | Use physical breadboard connections by default. Projects saved with **View → Enable Schematic and PCB** use the shared logical netlist. Returns LED brightness, display segments, meter readings, motor activity, damaged parts, warnings, net voltages, plus each board's Serial output and program errors. The optional `scopes` object reports minV, maxV and sample count for each connected scope channel. Check `notes` for sampling limits. |
| `measure` | Watch signals over time, like an oscilloscope: `signals` (`"LED1"` for brightness, `"U1.OUT"` or a net name for volts), `seconds` (default 2, max 30) and `settle` (start-up skipped first). Returns min/max/mean, `frequency_hz`, `duty`, the cycle count and a waveform sparkline per signal, plus damaged parts and warnings. Use it to check blink rates and PWM instead of reading one `simulate` snapshot. |
| `look` | See a view as a PNG picture with part labels drawn in (`breadboard`, `schematic` or `pcb`). Needs the running app: it works through the app's AI tab, or from `--mcp` while the app is open. Use it to check wiring and placement the way the user sees them. |
| `vep` | [Virtual electrical ports](#virtual-electrical-ports) for observation, finite sources, bidirectional lines and passive two-port networks. |
| `add_spec` / `remove_spec` | **Living specs**: requirements saved in the design (`LED1` frequency 1.5–2.5 Hz, a pin's swing, `no_damage`…), checked against the simulator right away and rechecked after edits. Click the canvas badge or open the specs editor from Tools to preview a waveform and edit requirements without an agent. `remove_spec {index}` drops one. |
| `check_specs` | Check every spec against the simulator. Add `{"tolerances":true}` for a [grouped tolerance scan](#grouped-tolerance-scan). |
| `autoroute` | Route the PCB (needs a `pcb_board` part under the components in the PCB view). |
| `run_drc` | Design rules check. |
| `export` | `gerber` (zip), `svg`, `bom`, `netlist`, `spice`, written to a file or returned inline. |

Parts and pins are referenced by label (`"R1"`) or id, and pins by id or name
(`"anode"`, `"GPIO2"`, `"D13"`). Coordinates are mils (1/1000 inch); breadboard
holes are 100 mil apart.

## Grouped tolerance scan

Call `check_specs` with `{"tolerances":true}` to run the nominal circuit and
up to twelve additional cases on a temporary copy. The project keeps its
original values, wiring and undo history. All resistors move in one direction,
all capacitors move in one direction, and all active DC supplies move together
(low, nominal or high). Each component uses its own `tolerance` percentage.
Defaults are ±5% for resistors, ±10% for capacitors (±20% electrolytic) and
±10% for batteries and enabled UTP1306 outputs. These are test assumptions.
A mixed group displays its lowest and highest percentages. Zero tolerance
fixes a value. The real-time inductor model uses a fixed series resistance,
so the scan excludes inductance. Opposing changes within a group and
intermediate values can produce different results.

For example, load `555 LED blinker` and add a frequency spec for `LED1` with
`min: 6` and `max: 8` in Hz. The nominal frequency passes. Scanning the 13
cases finds readings below 6 Hz and above 8 Hz. A second spec with limits
of 4 and 12 Hz passes all 13 cases.

The summary, `pass`, `measured` and waveform describe nominal operation.
Read each spec's `tolerance.holds` to check the entire scan. The object lists
`axes`, `cases` attempted and `samples` evaluated. Numeric checks report
`min`, `max` and `unit` over valid samples, with duty in percent. For a
range check these bounds include both waveform extrema. The first failing
case appears as `fails_at` and `measured_there`. An invalid setting, a value
outside model limits or an unavailable reading gives `error_at` and `error`.
Any error makes `holds` false, even when every valid sample passed.

### Wiring in one edit

For a single wire, pass `from_part`, `from_pin`, `to_part` and `to_pin`. The reply contains a
`connected` string and the `net` name. For a batch, pass `wires` alone with optional shared
`views` and `color`. For example, on a SYB-500 labelled BB1, these jumpers join two
terminal strips through the same segment of the left rail.

```json
{
  "wires": [["BB1.1u1", "BB1.1j8"], ["BB1.1a8", "BB1.1u15"]],
  "views": ["breadboard"],
  "color": "#11bb99"
}
```

Each string uses the first dot to separate the part label or numeric ID from the pin.
Use the single-wire form for labels containing dots. The batch returns an ordered
`connected` array with final net names. A malformed pair, unknown endpoint or pair
without a supported requested view rejects the entire batch. In the app, one undo
removes the whole batch.

Call `tidy_wires` separately for each view. The tool skips freehand wires, free ends, junctions and,
by default, existing bends without an automatic routing flag. It leaves wires without
a route untouched and rejects the edit if routing changes a conductor group.
`tidied` counts successful routes, including paths already tidy. `wires_in_view`
counts all wires in the view.

## Notes

* In an attached window, `Ctrl/⌘+Z` undoes ordinary document edits. It cannot
  roll back file exports, saves or library changes.
* Breadboard `simulate.netVoltages` keeps physical keys. A schematic symbol
  such as GND also appears when device pins match unambiguously across both
  graphs. Prefer `measure` with a pin reference when checking a particular node.
* Standalone (no app running), the server holds one design in memory. Call
  `save_design` to write it, then open the file in the app.
* If a client was started while no app was running and then edits that private
  design, it stays standalone for the rest of the session: attaching afterwards
  would silently swap the design under the assistant. Restart the client to attach.
* The record holds the token, so it is written with owner-only permissions on
  macOS/Linux and lives in your user profile on Windows. Tests can point the
  lookup somewhere else with the `DE_LIVE_DIR` environment variable.
* A dev board runs its Arduino sketch (`properties.code`) in the simulator's
  built-in interpreter. Without a sketch, it drives the pins listed in its
  `outputs` property (`HIGH`, `LOW`, `BLINK:ms`, `PWM:%`).
* Test it without an AI: `python3 tests/mcp_smoke_test.py path/to/ProtoVirtuo`
  (standalone) and `python3 tests/mcp_attach_test.py path/to/ProtoVirtuo`
  (attaching to a fake app). CI runs both on macOS and Linux on every push.
