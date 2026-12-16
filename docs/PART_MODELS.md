# Part models (`.dezpart`)

A part model tells ProtoVirtuo how to draw, wire and simulate a component.
It includes the name, description, internal pin connections, silkscreen text
and simulation model. Each view (breadboard, schematic and PCB) has its own
pin positions and drawing primitives.

To adapt an existing part, export a built-in model, edit the JSON and import
it again. MCP tools read and write the same JSON. To start from a datasheet,
write a short block and let ProtoVirtuo generate the package, pads, symbol
and silkscreen.

## Where models live

| Location | Details |
| --- | --- |
| User library | `<app data>/parts/*.dezpart`. Legacy paths include Windows `%APPDATA%\designElectronics\designElectronics\parts`, macOS `~/Library/Application Support/designElectronics/designElectronics/parts`, Linux `~/.local/share/designElectronics/designElectronics/parts` |
| In a project | Each `.dez` file embeds its models. Recipients can open the project without installing them. |
| Override | `DE_PARTS_DIR=/some/dir` sets a separate library path for tests or portable installs. `DE_NO_USER_PARTS=1` skips the user library. |

Find installed models under **Custom** in the parts bin or call `list_parts`
over MCP. If you delete a model from the library, existing projects keep
their embedded copies.

## File format

```json
{
  "format": "designElectronics-part",
  "version": 2,
  "meta": {
    "id": "74hc03",
    "name": "74HC03 Quad NAND",
    "category": "Logic",
    "datasheet": "https://www.ti.com/lit/ds/symlink/sn74hc03.pdf",
    "author": "Leon",
    "created": "2026-11-10",
    "source": "json",
    "tags": ["nand", "open-drain", "quad"],
    "notes": "Open-drain: add a pull-up.",
    "replaces": false
  },
  "part": {
    "type": "74hc03",
    "title": "74HC03 Quad NAND",
    "category": "Logic",
    "description": "Four 2-input NAND gates with open-drain outputs.",
    "datasheet": "https://www.ti.com/lit/ds/symlink/sn74hc03.pdf",
    "tags": "nand open-drain quad",
    "silkscreen": "74HC03",
    "labelPrefix": "U",
    "views": ["breadboard", "schematic", "pcb"],
    "sim": "logic",
    "simParams": "ODNAND 1,2>3;ODNAND 4,5>6;ODNAND 9,10>8;ODNAND 12,13>11",
    "properties": { "package": "DIP-14" },
    "propertyDefs": [
      { "key": "part", "label": "Part #", "options": ["74HC03"] },
      { "key": "package", "label": "Package", "options": ["DIP-14", "SOIC-14"] }
    ],
    "pins": [
      { "id": "1", "name": "1A", "breadboard": [-500, -400], "schematic": [-700, -300], "pcb": [-300, -300], "pad": 70, "drill": 38 }
    ],
    "buses": [],
    "holes": [],
    "graphics": {
      "breadboard": [ { "k": "rect", "a": [-400, -500], "b": [400, 500], "fill": "#2b2b30" } ],
      "schematic": [ { "k": "rect", "a": [-600, -400], "b": [600, 400], "fill": "#fff8d8", "stroke": "#202020", "w": 10 } ],
      "pcb": [ { "k": "rect", "a": [-350, -450], "b": [350, 450], "fill": "#1a1a1e" } ]
    }
  },
  "block": "[74HC03]\ntitle = Quad NAND\npackage = DIP-14\npins = 1A 1B 1Y …"
}
```

### `meta`

| key | meaning |
| --- | --- |
| `id` | Other tools refer to the part by this ID. Use lowercase letters, digits and `_`. The default is a slug of the name. |
| `name` | Display name. Defaults to `part.title`. |
| `category` | Parts-bin category (see `list_parts` for the list). Defaults to `part.category`, then `Custom`. |
| `datasheet` | URL, shown in the model info dialog and `get_part_info`. |
| `author`, `created`, `notes` | Free text, kept with the model. |
| `tags` | Extra search terms in an array or a string separated by spaces or commas. |
| `source` | The format used to create the model (`json` or `block`). |
| `replaces` | Set this to `true` to override a built-in type with the same ID. Otherwise, a matching ID prevents import. |

### `part`

The editor draws the part from this definition. All coordinates use mils (1/1000 inch).

| key | meaning |
| --- | --- |
| `type` | The type ID must match `meta.id` when both are present. |
| `title` | Shown in the bin and the Inspector. |
| `description` | One or two sentences. |
| `silkscreen` | Text printed on the body. The package generator supplies this text. Keep it if you draw the IC by hand. |
| `labelPrefix` | Reference designator prefix (`U`, `R`, `Q`…). |
| `views` | Any of `breadboard`, `schematic`, `pcb`. |
| `sim`, `simParams` | Simulation model. See [FILE_FORMAT.md](FILE_FORMAT.md#simulation-models-sim--simparams). Leave `sim` out for a pinout-only part. |
| `properties`, `propertyDefs` | Defaults and the editable fields the Inspector shows. |
| `pins` | One object per pin: `id`, `name`, a `[x, y]` position per view, and the PCB pad (`pad` diameter in mils, `drill` 0 for SMD, `padH` for oval pads, `square`). |
| `buses` | Arrays of pin indices that are joined inside the part, e.g. two ground pins. |
| `holes` | Non-plated PCB holes: `{ "at": [x, y], "diameter": 130 }`. |
| `graphics` | Drawing primitives per view (below). |

### Drawing primitives

Each entry requires `k`. Optional fields are `w` (stroke width), `stroke`, `fill` and `tag`.

| `k` | fields |
| --- | --- |
| `line` | `a`, `b` |
| `rect` | `a`, `b` (corners), `r` (corner radius) |
| `circle` | `c`, `r` |
| `arc` | `c`, `r`, `a0`, `a1` (degrees, clockwise) |
| `text` | `at`, `text`, `size`, `align` (0 left, 1 centre, 2 right) |
| `poly` | `pts` (filled when it has a `fill`, a polyline when it only has a stroke) |

Set `tag` to 1 for an LED lens that glows during simulation or 2 for a meter display.

## The short way: a datasheet block

Write one block per model using the built-in library format
([parts/README.md](../parts/README.md)). ProtoVirtuo generates the package
outline, pads, pin positions, schematic box, silkscreen and the
`part`/`package` properties.

```
[74HC03]
title     = Quad 2-Input NAND (Open Collector)
category  = Logic
desc      = Four 2-input NAND gates with open-drain outputs.
datasheet = https://www.ti.com/lit/ds/symlink/sn74hc03.pdf
package   = DIP-14, SOIC-14, TSSOP-14
pins      = 1A 1B 1Y 2A 2B 2Y GND 3Y 3A 3B 4Y 4A 4B VCC
sim       = logic
simParams = ODNAND 1,2>3;ODNAND 4,5>6;ODNAND 9,10>8;ODNAND 12,13>11
```

To import a block over MCP, pass it to the import tool.

```json
{ "name": "import_part_model", "arguments": { "block": "[74HC03]\ntitle = Quad NAND\npackage = DIP-14\npins = …" } }
```

To import from a file, use `{ "format": "designElectronics-part", "version": 2, "block": "[74HC03]\n…" }`.

A block cannot describe custom artwork. To customise the drawing, import
the block, export the model and edit the drawing primitives in the exported
JSON.

## Checks

Both `import_part_model` and the Import Part dialog reject a model if any of these conditions apply.

* the type ID is missing or contains a character outside `[a-z0-9_]`
* there are no pins, or two pins share an ID
* a pin position is not a finite number, or a pad has a non-positive size
* a bus names a pin index that doesn't exist
* two pads overlap
* the model has no views
* the type collides with a built-in part and `meta.replaces` is not `true`

If the simulation model, breadboard drawing or schematic symbol is missing,
ProtoVirtuo shows a warning and still installs the model.

## Over MCP

| Tool | Use |
| --- | --- |
| `list_part_models` | `{query, scope: all\|builtin\|custom}` — what is available, with its file. |
| `get_part_model` | `{type}` — the full document, same shape as above. |
| `import_part_model` | `{path}` or `{json}` or `{block}`, plus `overwrite` — validate, write to the library, register. |
| `export_part_model` | `{type, path?}` — write a `.dezpart`; without `path`, the JSON comes back inline. |
| `delete_part_model` | `{type}` — remove an installed model. |

To model a new chip, start with one that has a similar layout.

1. `export_part_model {"type": "74hc00"}`.
2. Change the ID, title, datasheet, pin names and `simParams`.
3. `import_part_model {"json": …, "overwrite": true}`.
4. `add_part {"type": "74hc99"}`, wire it, `simulate`.

## Model versions

A `.dezpart` model is `{"format":"designElectronics-part","version":N,...}`. Version 2
is the classic format. ProtoVirtuo writes version 3 when the definition includes
imported MESH artwork, such as Fritzing fills with holes. Older builds cannot
draw those fills, so they reject the file with `UNSUPPORTED_VERSION`.
