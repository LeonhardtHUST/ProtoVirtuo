#!/usr/bin/env python3
"""Independent conductor-partition oracle for ProtoVirtuo / designElectronics.

This module is deliberately standalone: it parses project JSON and product MCP
payloads directly and never imports, links or executes product code. The rules
below are transcribed from ``docs/contracts/v1.md`` (Document, catalog and
assembly semantics) and the frozen vocabulary in ``specs/GEOMETRY.md`` §5:

* explicit wires carry ``points`` and ``from``/``to`` attachments; an attachment
  is ``null`` (free endpoint), a pin, or a junction;
* junctions join the wire ends explicitly bound to them, never a visual T;
* breadboard strips and every other internal bus come from the part
  definition's own ``buses`` (never hard-coded);
* a free endpoint contacts a compatible pin within 15 mil, and another free
  endpoint within 3 mil (Euclidean, same view);
* pin-to-pin contact is 15 mil between pins of different parts;
* PCB wires are same-layer for free-end contact; a PCB pin is eligible on its
  pad layer(s); a bound PCB wire must use a layer declared by the referenced
  pin's pad or the referenced junction's ``layers``; a junction with both
  layers carries an explicit ``via`` bridge;
* named nets join on ``(scope, ASCII-folded name)``. Native projects carry an
  explicit ``net_scope``; legacy ``netLabels`` live in the global scope, with
  0.9.0 label cleanup and case folding.

Two source kinds are supported:

``project``
    A ``.dez`` file: native ``ProtoVirtuo`` v4 (``resources`` with embedded
    part documents, ``named_nets``, ``junctions``) or legacy
    ``designElectronics`` v1-v4 (``library``, ``netLabels``). Full geometry is
    available, so the partition covers every rule above.

``get_design``
    An MCP ``get_design`` payload. It documents parts, placements, wire
    attachments and product-reported nets, but not pin geometry, wire points,
    junctions or net labels. The oracle can only rebuild the *explicitly
    documented* conductors (wire attachments); the other rules are reported as
    unavailable and the diff is marked ``comparable: false`` instead of
    pretending to be a verdict.

The comparison target is a product-produced payload: ``get_design``'s ``nets``
array or the ``export`` netlist (XML, or the MCP tool JSON wrapper around it).

Stable conductor keys follow the contract: a pure-wire conductor is
``wire:<lowest wire id>``; any other conductor is ``pin:<part id>:<pin id>``
using its lowest ``(part, pin)``. Diff rows are sorted by ``(kind, key)`` so two
runs over the same inputs produce byte-identical reports.
"""

from __future__ import annotations

import argparse
import json
import math
import sys
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path

VIEWS = ("breadboard", "schematic", "pcb")
BB, SCH, PCB = 0, 1, 2

PIN_CONTACT = 15.0       # mil, pin <-> anything physical
FREE_END_CONTACT = 3.0   # mil, free end <-> free end
EPS = 1e-9
NET_NAME_MAX = 48        # bytes, trimmed

NATIVE = "native"
LEGACY090 = "legacy090"
LEGACY087 = "legacy087"


class OracleError(RuntimeError):
    """A malformed oracle input, with a stable machine-readable code."""

    def __init__(self, code, detail=""):
        super().__init__(f"{code}: {detail}" if detail else code)
        self.code = code
        self.detail = detail


# ---------------------------------------------------------------------------
# Small helpers
# ---------------------------------------------------------------------------

def fold_name(name):
    """ASCII-only case fold, the conductor-name key of every semantics."""
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in name)


def clean_legacy_name(raw):
    """0.9.0 ``cleanNetName``: drop control bytes, trim spaces, clip to 48 bytes."""
    text = "".join(c for c in raw if ord(c) >= 32)
    text = text.strip(" ")
    encoded = text.encode("utf-8", "surrogatepass")
    if len(encoded) > NET_NAME_MAX:
        encoded = encoded[:NET_NAME_MAX]
        try:
            text = encoded.decode("utf-8")
        except UnicodeDecodeError:
            raise OracleError("NET_LABEL_UNREPRESENTABLE", "legacy name clipped mid-UTF-8") from None
    return text


def _is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _point(value):
    return (isinstance(value, list) and len(value) == 2 and
            _is_number(value[0]) and _is_number(value[1]))


def _vec(value):
    return (float(value[0]), float(value[1]))


def _dist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def _rot_dir(point, quarter_turns, flip):
    """``Xform::dir``: mirror first, then rotate clockwise (y down)."""
    x, y = point
    if flip:
        x = -x
    q = quarter_turns % 4
    if q == 1:
        return (-y, x)
    if q == 2:
        return (-x, -y)
    if q == 3:
        return (y, -x)
    return (x, y)


# ---------------------------------------------------------------------------
# Normalised document model
# ---------------------------------------------------------------------------

@dataclass
class PinDef:
    id: str
    name: str
    pos: dict            # view name -> (x, y), part-local
    drill: float = 38.0

    @property
    def smd(self):
        return self.drill <= 0


@dataclass
class PartDef:
    type: str
    title: str
    pins: list
    buses: list          # list of lists of pin indices
    views: frozenset
    net_prop: str | None
    is_breadboard: bool
    defaults: dict = field(default_factory=dict)

    def pin_index(self, pin_id):
        for index, pin in enumerate(self.pins):
            if pin.id == pin_id:
                return index
        return -1


@dataclass
class Placement:
    at: tuple = (0.0, 0.0)
    rotation: int = 0     # quarter turns
    flip: bool = False


@dataclass
class Part:
    id: object            # int for projects, label for get_design payloads
    label: str
    type: str
    definition: PartDef
    placement: dict = field(default_factory=dict)   # view name -> Placement
    properties: dict = field(default_factory=dict)
    net_scope: str = ""   # "" = global; otherwise local scope id

    def in_view(self, view):
        return view in self.definition.views

    def prop(self, key, default=""):
        if key in self.properties:
            return self.properties[key]
        return self.definition.defaults.get(key, default)

    def pin_pos(self, pin_index, view):
        pin = self.definition.pins[pin_index]
        local = pin.pos.get(view)
        if local is None:
            raise OracleError("PIN_VIEW_MISSING", f"{self.label}.{pin.id} has no {view} position")
        place = self.placement.get(view, Placement())
        dx, dy = _rot_dir(local, place.rotation, place.flip)
        return (place.at[0] + dx, place.at[1] + dy)


@dataclass
class WireEnd:
    kind: str             # "free" | "pin" | "junction"
    part: object = -1     # int part id (project) or label (get_design)
    pin: int = -1
    junction: int = 0


@dataclass
class Wire:
    id: int
    view: int
    points: list
    ends: list            # two WireEnd
    layer: int = 0        # PCB only: 0 top, 1 bottom


@dataclass
class Junction:
    id: int
    view: int
    at: tuple
    layers: int = 0       # PCB bit mask: 1 top, 2 bottom
    via: bool = False


@dataclass
class NetLabel:
    part: object
    pin: int
    name: str
    scope: str = ""       # "" = global


@dataclass
class Coverage:
    complete: bool = True
    unavailable: list = field(default_factory=list)
    notes: list = field(default_factory=list)

    def to_json(self):
        return {"complete": self.complete,
                "unavailable_rules": list(self.unavailable),
                "notes": list(self.notes)}


@dataclass
class Document:
    source_kind: str
    format: str
    version: int
    semantics: str
    parts: list
    wires: list
    junctions: dict
    labels: list
    coverage: Coverage
    issues: list = field(default_factory=list)

    def part(self, part_id):
        for part in self.parts:
            if part.id == part_id:
                return part
        return None


# ---------------------------------------------------------------------------
# Project (.dez) parsing
# ---------------------------------------------------------------------------

def _pin_positions(entry):
    positions = {}
    for view in VIEWS:
        value = entry.get(view)
        if _point(value):
            positions[view] = _vec(value)
    return positions


def _def_from_descriptor(document, fallback_type):
    part = document.get("part") if isinstance(document, dict) else None
    if not isinstance(part, dict):
        raise OracleError("DEFINITION_INVALID", "resource document has no part object")
    views = part.get("views")
    if isinstance(views, list):
        in_views = frozenset(v for v in views if v in VIEWS)
    else:
        in_views = frozenset(VIEWS)  # tolerate descriptors without an explicit view list
    pins = []
    for entry in part.get("pins") or []:
        if not isinstance(entry, dict) or not isinstance(entry.get("id"), str):
            raise OracleError("DEFINITION_INVALID", "pin without a stable string id")
        pins.append(PinDef(entry["id"], entry.get("name", entry["id"]),
                           _pin_positions(entry), float(entry.get("drill", 38))))
    by_id = {pin.id: index for index, pin in enumerate(pins)}
    buses = []
    for bus in part.get("buses") or []:
        indices = [by_id.get(pin_id, -1) for pin_id in bus]
        if len(indices) > 1 and all(index >= 0 for index in indices):
            buses.append(indices)
    return PartDef(type=part.get("type", fallback_type), title=part.get("title", fallback_type),
                   pins=pins, buses=buses, views=in_views,
                   net_prop=part.get("netProp") or None,
                   is_breadboard=bool(part.get("isBreadboard")),
                   defaults=dict(part.get("properties") or {}))


def _placement(entry):
    place = Placement()
    if isinstance(entry, dict):
        if _point(entry.get("at")):
            place.at = _vec(entry["at"])
        rotation = entry.get("rotation", entry.get("rot", 0))
        if _is_number(rotation):
            place.rotation = int(round(float(rotation))) // 90
        place.flip = bool(entry.get("flip"))
    return place


def _net_scope(part_id, scope, issues):
    if scope is None:
        return ""
    if not isinstance(scope, dict):
        issues.append({"code": "NET_SCOPE_INVALID", "part": part_id})
        return ""
    if scope.get("kind") == "global":
        return ""
    if scope.get("kind") == "local" and isinstance(scope.get("id"), str):
        return scope["id"]
    issues.append({"code": "NET_SCOPE_INVALID", "part": part_id})
    return ""


def _parse_native(data):
    issues = []
    resources = {}
    for index, row in enumerate(data.get("resources") or []):
        if not isinstance(row, dict):
            raise OracleError("RESOURCE_INVALID", f"/resources/{index}")
        key = (row.get("kind"), row.get("id"), row.get("variant", "default"))
        document = row.get("document")
        if not isinstance(document, dict):
            raise OracleError("RESOURCE_INVALID", f"/resources/{index}/document")
        resources[key] = document

    parts, labels_seen = [], set()
    for index, entry in enumerate(data.get("parts") or []):
        ref = entry.get("definition")
        if not isinstance(ref, dict):
            raise OracleError("DEFINITION_REF_INVALID", f"/parts/{index}/definition")
        key = (ref.get("kind"), ref.get("id"), ref.get("variant", "default"))
        document = resources.get(key)
        if document is None:
            raise OracleError("DEFINITION_UNRESOLVED", f"/parts/{index}/definition {key}")
        definition = _def_from_descriptor(document, ref.get("id", ""))
        placement = {view: _placement(value)
                     for view, value in (entry.get("placement") or {}).items() if view in VIEWS}
        label = entry.get("label", "")
        if label in labels_seen:
            raise OracleError("DUPLICATE_LABEL", label)
        labels_seen.add(label)
        part_id = entry.get("id")
        if not isinstance(part_id, int) or isinstance(part_id, bool):
            raise OracleError("PART_ID_INVALID", f"/parts/{index}/id")
        part = Part(id=part_id, label=label, type=definition.type,
                    definition=definition, placement=placement,
                    properties=dict(entry.get("properties") or {}))
        if definition.net_prop:
            part.net_scope = _net_scope(part.id, entry.get("net_scope"), issues)
        parts.append(part)

    by_id = {part.id: part for part in parts}
    labels = []
    for index, entry in enumerate(data.get("named_nets") or []):
        owner = by_id.get(entry.get("part"))
        if owner is None:
            raise OracleError("NAMED_PIN_UNRESOLVED", f"/named_nets/{index}/part")
        pin = owner.definition.pin_index(entry.get("pin", "")) if isinstance(entry.get("pin"), str) else -1
        if pin < 0:
            raise OracleError("NAMED_PIN_UNRESOLVED", f"/named_nets/{index}/pin")
        name = entry.get("name")
        if not isinstance(name, str) or not name:
            raise OracleError("NET_LABEL_UNREPRESENTABLE", f"/named_nets/{index}/name")
        if len(name.encode("utf-8", "surrogatepass")) > NET_NAME_MAX:
            raise OracleError("NET_LABEL_UNREPRESENTABLE", f"/named_nets/{index}/name")
        labels.append(NetLabel(owner.id, pin, name,
                               _net_scope(owner.id, entry.get("net_scope"), issues)))

    junctions = {}
    for index, entry in enumerate(data.get("junctions") or []):
        if not isinstance(entry.get("id"), int) or isinstance(entry.get("id"), bool):
            raise OracleError("JUNCTION_INVALID", f"/junctions/{index}/id")
        view = VIEWS.index(entry["view"]) if entry.get("view") in VIEWS else -1
        if view < 0 or not _point(entry.get("at")):
            raise OracleError("JUNCTION_INVALID", f"/junctions/{index}")
        layers = 0
        if view == PCB:
            for name in entry.get("layers") or []:
                layers |= {"top": 1, "bottom": 2}.get(name, 0)
        junctions[entry["id"]] = Junction(entry["id"], view, _vec(entry["at"]), layers,
                                          bool(entry.get("via")))

    wires = []
    for index, entry in enumerate(data.get("wires") or []):
        view = VIEWS.index(entry["view"]) if entry.get("view") in VIEWS else -1
        points = entry.get("points")
        if view < 0 or not isinstance(points, list) or len(points) < 2 or not all(_point(p) for p in points):
            raise OracleError("WIRE_INVALID", f"/wires/{index}")
        ends = []
        for key in ("from", "to"):
            binding = entry.get(key)
            if binding is None:
                ends.append(WireEnd("free"))
            elif not isinstance(binding, dict):
                raise OracleError("WIRE_BINDING_INVALID", f"/wires/{index}/{key}")
            elif binding.get("kind") == "pin":
                owner = by_id.get(binding.get("part"))
                pin = owner.definition.pin_index(binding.get("pin", "")) if owner and isinstance(binding.get("pin"), str) else -1
                if pin < 0:
                    raise OracleError("WIRE_BINDING_INVALID", f"/wires/{index}/{key}")
                ends.append(WireEnd("pin", owner.id, pin))
            elif binding.get("kind") == "junction":
                ref = binding.get("junction")
                if ref not in junctions:
                    raise OracleError("WIRE_BINDING_INVALID", f"/wires/{index}/{key}")
                ends.append(WireEnd("junction", junction=ref))
            else:
                raise OracleError("WIRE_BINDING_INVALID", f"/wires/{index}/{key}")
        wire_id = entry.get("id")
        if not isinstance(wire_id, int) or isinstance(wire_id, bool):
            raise OracleError("WIRE_INVALID", f"/wires/{index}/id")
        layer = 1 if entry.get("layer") == "bottom" else 0
        wires.append(Wire(wire_id, view, [_vec(p) for p in points], ends, layer))

    return Document("project", data.get("format", ""), int(data.get("version", 0)), NATIVE,
                    parts, wires, junctions, labels, Coverage(complete=True), issues)


def _parse_legacy(data):
    issues = []
    library = {}
    for row in data.get("library") or []:
        if isinstance(row, dict) and isinstance(row.get("type"), str):
            library[row["type"]] = row

    parts, labels_seen = [], set()
    for index, entry in enumerate(data.get("parts") or []):
        type_name = entry.get("type")
        if not isinstance(type_name, str) or type_name not in library:
            raise OracleError("LEGACY_DEFINITION_UNRESOLVED", f"/parts/{index}/type {type_name!r}")
        definition = _def_from_descriptor({"part": library[type_name]}, type_name)
        placement = {view: _placement(value)
                     for view, value in (entry.get("views") or {}).items() if view in VIEWS}
        label = entry.get("label", "")
        labels_seen.add(label)
        part_id = entry.get("id")
        if not isinstance(part_id, int) or isinstance(part_id, bool):
            raise OracleError("PART_ID_INVALID", f"/parts/{index}/id")
        parts.append(Part(id=part_id, label=label, type=type_name,
                          definition=definition, placement=placement,
                          properties=dict(entry.get("props") or {})))
    by_id = {part.id: part for part in parts}

    labels = []
    for index, entry in enumerate(data.get("netLabels") or []):
        owner = by_id.get(entry.get("part"))
        pin = entry.get("pin")
        if owner is None or not isinstance(pin, int) or isinstance(pin, bool):
            issues.append({"code": "LEGACY_LABEL_MISSING_PART_OR_PIN", "pointer": f"/netLabels/{index}"})
            continue
        if pin < 0 or pin >= len(owner.definition.pins):
            issues.append({"code": "LEGACY_LABEL_MISSING_PIN", "pointer": f"/netLabels/{index}/pin"})
            continue
        raw = entry.get("name") if isinstance(entry.get("name"), str) else ""
        name = clean_legacy_name(raw)
        if not name:
            issues.append({"code": "LEGACY_LABEL_EMPTY_NAME", "pointer": f"/netLabels/{index}/name"})
            continue
        labels.append(NetLabel(owner.id, pin, name, ""))  # legacy labels are global
    # Last valid entry for the same pin wins, exactly like the legacy reader.
    deduped, positions = [], {}
    for label in labels:
        seat = positions.get((label.part, label.pin))
        if seat is None:
            positions[(label.part, label.pin)] = len(deduped)
            deduped.append(label)
        else:
            deduped[seat] = label
    labels = deduped

    wires = []
    for index, entry in enumerate(data.get("wires") or []):
        view = VIEWS.index(entry["view"]) if entry.get("view") in VIEWS else -1
        points = entry.get("points")
        if view < 0 or not isinstance(points, list) or len(points) < 2 or not all(_point(p) for p in points):
            raise OracleError("WIRE_INVALID", f"/wires/{index}")
        ends = []
        for key in ("from", "to"):
            binding = entry.get(key)
            if not isinstance(binding, dict):
                ends.append(WireEnd("free"))
                continue
            owner = by_id.get(binding.get("part"))
            pin = owner.definition.pin_index(binding.get("pin", "")) if owner and isinstance(binding.get("pin"), str) else -1
            if pin < 0:
                ends.append(WireEnd("free"))
                issues.append({"code": "LEGACY_WIRE_BINDING_IGNORED", "pointer": f"/wires/{index}/{key}"})
            else:
                ends.append(WireEnd("pin", owner.id, pin))
        wire_id = entry.get("id")
        if not isinstance(wire_id, int) or isinstance(wire_id, bool):
            raise OracleError("WIRE_INVALID", f"/wires/{index}/id")
        wires.append(Wire(wire_id, view, [_vec(p) for p in points], ends,
                          1 if entry.get("layer") == "bottom" else 0))

    version = int(data.get("version", 1))
    if version < 4 and labels:
        # The 0.9.0 reader rejects labels on a pre-v4 file; keep the graph
        # semantics right (they are ignored) and expose the format finding.
        issues.append({"code": "LEGACY_LABEL_VERSION", "pointer": "/netLabels"})
        labels = []
    semantics = (LEGACY090 if (version == 4 or
                               str(data.get("app", "")).startswith("designElectronics 0.9.0"))
                 else LEGACY087)
    return Document("project", data.get("format", ""), version, semantics,
                    parts, wires, {}, labels, Coverage(complete=True), issues)


# ---------------------------------------------------------------------------
# MCP get_design payload parsing (partial, explicitly documented conductors)
# ---------------------------------------------------------------------------

def _payload_token(text):
    """``"R1.pin1"`` -> ``("R1", "pin1")``; ``"free"``/``"?"`` -> None."""
    if not isinstance(text, str) or text in ("free", "?"):
        return None
    label, _, pin = text.rpartition(".")
    if not label or not pin:
        return None
    return (label, pin)


def _parse_get_design(data):
    coverage = Coverage(complete=False)
    coverage.unavailable = ["internal_bus", "pin_contact", "free_end_contact",
                            "endpoint_junction", "scoped_named_net", "pcb_layer_semantics"]
    coverage.notes = ["get_design does not report pin geometry, wire points, junctions or net labels; "
                      "only explicit wire attachments can be rebuilt"]

    parts, seen = [], set()
    for entry in data.get("parts") or []:
        label = entry.get("label")
        if not isinstance(label, str) or not label:
            continue
        if label in seen:
            raise OracleError("DUPLICATE_LABEL", label)
        seen.add(label)
        definition = PartDef(type=str(entry.get("type", "")), title=str(entry.get("title", "")),
                             pins=[], buses=[], views=frozenset(VIEWS), net_prop=None,
                             is_breadboard=False, defaults=dict(entry.get("properties") or {}))
        # ``pins`` is present when the caller passes an add_part result; the bare
        # get_design part summary does not carry pin ids.
        for pin_entry in entry.get("pins") or []:
            if isinstance(pin_entry, dict) and isinstance(pin_entry.get("id"), str):
                definition.pins.append(PinDef(pin_entry["id"], pin_entry.get("name", pin_entry["id"]), {}))
        scope = entry.get("net_scope")
        parts.append(Part(id=label, label=label, type=definition.type, definition=definition,
                          placement={}, properties=dict(entry.get("properties") or {}),
                          net_scope=(scope.get("id", "") if isinstance(scope, dict) else "")))
    by_label = {part.label: part for part in parts}

    labels = []
    for entry in data.get("named_nets") or data.get("net_labels") or []:
        label = entry.get("label") if isinstance(entry.get("label"), str) else None
        if label is None and isinstance(entry.get("part"), str):
            label = entry["part"]
        owner = by_label.get(label)
        if owner is None or not isinstance(entry.get("name"), str) or not entry["name"]:
            continue
        pin = entry.get("pin")
        index = owner.definition.pin_index(pin) if isinstance(pin, str) else -1
        if index < 0 and isinstance(pin, int) and not isinstance(pin, bool) and 0 <= pin < len(owner.definition.pins):
            index = pin
        if index < 0:
            continue
        scope = ""
        raw_scope = entry.get("net_scope")
        if isinstance(raw_scope, dict) and raw_scope.get("kind") == "local":
            scope = raw_scope.get("id", "")
        labels.append(NetLabel(owner.label, index, entry["name"], scope))

    wires = []
    for entry in data.get("wires") or []:
        view = VIEWS.index(entry["view"]) if entry.get("view") in VIEWS else -1
        if view < 0:
            continue
        ends = []
        for key in ("from", "to"):
            token = _payload_token(entry.get(key))
            if token is None:
                ends.append(WireEnd("free"))
                continue
            owner = by_label.get(token[0])
            if owner is None:
                ends.append(WireEnd("free"))
                continue
            index = owner.definition.pin_index(token[1])
            ends.append(WireEnd("pin", owner.label, index) if index >= 0 else WireEnd("free"))
        points = entry.get("points")
        if isinstance(points, list) and len(points) >= 2 and all(_point(p) for p in points):
            wires.append(Wire(entry.get("id", len(wires)), view, [_vec(p) for p in points], ends))
        else:
            wires.append(Wire(entry.get("id", len(wires)), view, [], ends))
    return Document("get_design", "get_design", 0, NATIVE, parts, wires, {}, labels, coverage)


# ---------------------------------------------------------------------------
# Loading
# ---------------------------------------------------------------------------

def _read_json(source):
    if isinstance(source, dict):
        return source
    if hasattr(source, "read"):
        return json.load(source)
    path = Path(source)
    if path.is_dir():
        raise OracleError("SOURCE_INVALID", f"{path} is a directory")
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        raise OracleError("SOURCE_NOT_FOUND", str(path)) from None
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        raise OracleError("SOURCE_INVALID", f"{path}: {exc}") from None


def load_document(source, *, kind=None):
    """Load a ``.dez`` project or MCP ``get_design`` payload into the oracle model."""
    data = _read_json(source)
    if not isinstance(data, dict):
        raise OracleError("SOURCE_INVALID", "top-level JSON is not an object")
    if kind is None:
        if "format" in data:
            kind = "project"
        elif isinstance(data.get("nets"), list) and isinstance(data.get("parts"), list):
            kind = "get_design"
        else:
            raise OracleError("SOURCE_INVALID", "neither a project nor a get_design payload")
    if kind == "project":
        if data.get("format") == "ProtoVirtuo":
            if data.get("version") != 4:
                raise OracleError("PROJECT_VERSION_UNSUPPORTED", f"ProtoVirtuo v{data.get('version')}")
            return _parse_native(data)
        if data.get("format") == "designElectronics":
            if not isinstance(data.get("version"), int) or data["version"] not in (1, 2, 3, 4):
                raise OracleError("PROJECT_VERSION_UNSUPPORTED", f"designElectronics v{data.get('version')}")
            return _parse_legacy(data)
        raise OracleError("PROJECT_FORMAT_UNSUPPORTED", str(data.get("format")))
    if kind == "get_design":
        return _parse_get_design(data)
    raise OracleError("SOURCE_KIND_UNSUPPORTED", str(kind))


# ---------------------------------------------------------------------------
# Conductor partition
# ---------------------------------------------------------------------------

class _DSU:
    def __init__(self):
        self.parent = {}

    def add(self, key):
        self.parent.setdefault(key, key)
        return key

    def find(self, key):
        self.add(key)
        root = key
        while self.parent[root] != root:
            root = self.parent[root]
        while self.parent[key] != root:
            self.parent[key], key = root, self.parent[key]
        return root

    def union(self, first, second):
        a, b = self.find(first), self.find(second)
        if a != b:
            lo, hi = (a, b) if a <= b else (b, a)
            self.parent[hi] = lo


@dataclass
class Conductor:
    key: str
    pins: list            # sorted tokens "label.pin"
    wires: list           # sorted wire ids
    name: str = ""

    @property
    def pure_wire(self):
        return not self.pins


@dataclass
class Partition:
    conductors: list                  # list[Conductor], sorted by key
    pin_to_key: dict                  # "label.pin" -> conductor key
    part_of: dict                     # "label.pin" -> Part (project) or None
    coverage: Coverage
    issues: list = field(default_factory=list)

    def by_key(self):
        return {conductor.key: conductor for conductor in self.conductors}

    def to_json(self):
        return {"coverage": self.coverage.to_json(),
                "conductors": [{"key": c.key, "pins": c.pins, "wires": c.wires,
                                "pure_wire": c.pure_wire, "name": c.name}
                               for c in self.conductors],
                "issues": list(self.issues)}


def _token(part_label, pin_id):
    return f"{part_label}.{pin_id}"


def _pin_layers(part, pin_index, semantics):
    if semantics != NATIVE or VIEWS[PCB] not in part.definition.views:
        return 3
    pin = part.definition.pins[pin_index]
    if not pin.smd:
        return 3
    return 2 if part.placement.get("pcb", Placement()).flip else 1


def _build_full(doc):
    """Partition for a project document: every contract rule, in every view."""
    dsu = _DSU()
    native = doc.semantics == NATIVE
    pin_node = {}
    pin_info = {}          # node -> (label, pin id, part key, pin index)
    issues = list(doc.issues)

    for part in doc.parts:
        for index, pin in enumerate(part.definition.pins):
            node = ("p", part.id, index)
            pin_node[(part.id, index)] = node
            pin_info[node] = (part.label, pin.id, part.id, index)
            dsu.add(node)
    for wire in doc.wires:
        dsu.add(("w", wire.id))

    for view_index, view_name in enumerate(VIEWS):
        pcb = view_index == PCB
        in_view = [part for part in doc.parts if part.in_view(view_name)]

        # 1. Declared internal buses (breadboard strips, headers, ...).
        for part in in_view:
            for bus in part.definition.buses:
                first = pin_node.get((part.id, bus[0]))
                if first is None:
                    continue
                for member in bus[1:]:
                    other = pin_node.get((part.id, member))
                    if other is not None:
                        dsu.union(first, other)

        # 2. Pins of different parts within 15 mil (physical contact).
        grid = {}
        for part in in_view:
            for index in range(len(part.definition.pins)):
                position = part.pin_pos(index, view_name)
                cell = (int(math.floor(position[0] / 100.0)), int(math.floor(position[1] / 100.0)))
                grid.setdefault(cell, []).append((position, part.id, index))
        for part in in_view:
            for index in range(len(part.definition.pins)):
                position = part.pin_pos(index, view_name)
                node = pin_node[(part.id, index)]
                cx, cy = int(math.floor(position[0] / 100.0)), int(math.floor(position[1] / 100.0))
                for dx in (-1, 0, 1):
                    for dy in (-1, 0, 1):
                        for other_pos, other_part, other_pin in grid.get((cx + dx, cy + dy), ()):
                            if other_part == part.id:
                                continue
                            if _dist(position, other_pos) > PIN_CONTACT + EPS:
                                continue
                            if native and pcb:
                                mine = _pin_layers(part, index, doc.semantics)
                                theirs = _pin_layers(doc.part(other_part), other_pin, doc.semantics)
                                if not (mine & theirs):
                                    continue
                            dsu.union(node, pin_node[(other_part, other_pin)])

        # 3. Named nets scoped to this view (symbols and explicit labels).
        named = {}
        for part in in_view:
            if not part.definition.net_prop or not part.definition.pins:
                continue
            name = part.prop(part.definition.net_prop)
            _add_named(dsu, named, doc.semantics, part.net_scope, name,
                       pin_node[(part.id, 0)], issues)
        if doc.semantics != LEGACY087:  # 0.8.7 predates pin labels entirely
            for label in doc.labels:
                owner = doc.part(label.part)
                if owner is None or not owner.in_view(view_name) or label.pin < 0:
                    continue
                _add_named(dsu, named, doc.semantics, label.scope, label.name,
                           pin_node[(label.part, label.pin)], issues)

        # 4. Wires in this view. Every endpoint that participates in endpoint
        #    proximity lands in its layer bucket first; the contact pass then
        #    queries only the buckets (same-layer PCB, one bucket otherwise).
        ends_by_layer = [{}, {}]
        junction_owner = {}
        for wire in doc.wires:
            if wire.view != view_index or len(wire.points) < 2:
                continue
            node = ("w", wire.id)
            layer = wire.layer if (pcb and native) else 0
            for end_index, end in enumerate(wire.ends):
                point = wire.points[0] if end_index == 0 else wire.points[-1]
                if end.kind == "junction" and native:
                    junction = doc.junctions.get(end.junction)
                    if junction is None or junction.view != view_index:
                        issues.append({"code": "JUNCTION_BINDING_INVALID", "wire": wire.id,
                                       "end": end_index})
                        continue
                    point = junction.at
                    if pcb and not (junction.layers & (1 << layer)):
                        issues.append({"code": "JUNCTION_LAYER_MISMATCH", "wire": wire.id,
                                       "junction": junction.id})
                    first = junction_owner.setdefault(junction.id, node)
                    if first != node:
                        dsu.union(first, node)
                elif end.kind == "pin":
                    target = pin_node.get((end.part, end.pin))
                    if target is None:
                        issues.append({"code": "WIRE_BINDING_INVALID", "wire": wire.id, "end": end_index})
                        continue
                    # Legacy readers snap a bound endpoint onto the pin; native
                    # files already store the exact position.
                    if not native:
                        point = doc.part(end.part).pin_pos(end.pin, view_name)
                    layer_ok = True
                    if pcb and native and not (_pin_layers(doc.part(end.part), end.pin, doc.semantics)
                                               & (1 << layer)):
                        issues.append({"code": "WIRE_PIN_LAYER_MISMATCH", "wire": wire.id,
                                       "end": end_index})
                        layer_ok = False
                    if not native:
                        ends_by_layer[layer][(wire.id, end_index)] = point
                    if layer_ok:
                        dsu.union(node, target)
                else:  # free endpoint: pin contact within 15 mil
                    ends_by_layer[layer][(wire.id, end_index)] = point
                    for part in in_view:
                        for pin_index in range(len(part.definition.pins)):
                            pin_pos = part.pin_pos(pin_index, view_name)
                            if _dist(point, pin_pos) > PIN_CONTACT + EPS:
                                continue
                            if native and pcb:
                                if not (_pin_layers(part, pin_index, doc.semantics) & (1 << layer)):
                                    continue
                            dsu.union(node, pin_node[(part.id, pin_index)])

        # 5. Endpoint proximity (3 mil) between endpoints on the same layer.
        for layer in (0, 1):
            endpoints = list(ends_by_layer[layer].items())
            for (wire_id, end_index), point in endpoints:
                for (other_wire, other_end), other_point in endpoints:
                    if other_wire == wire_id:
                        continue
                    if _dist(point, other_point) <= FREE_END_CONTACT + EPS:
                        dsu.union(("w", wire_id), ("w", other_wire))

    # 6. Global named-net joins: the same (scope, folded name) joins across views.
    named = {}
    for part in doc.parts:
        if not part.definition.net_prop or not part.definition.pins:
            continue
        name = part.prop(part.definition.net_prop)
        _add_named(dsu, named, doc.semantics, part.net_scope, name,
                   pin_node[(part.id, 0)], issues)
    if doc.semantics != LEGACY087:
        for label in doc.labels:
            owner = doc.part(label.part)
            if owner is None or label.pin < 0:
                continue
            _add_named(dsu, named, doc.semantics, label.scope, label.name,
                       pin_node[(label.part, label.pin)], issues)

    part_of = {}
    for node, (label, pin_id, _part_key, _index) in pin_info.items():
        part_of[_token(label, pin_id)] = doc.part(node[1])
    return _collect(dsu, pin_info, part_of, doc, issues)


def _add_named(dsu, representatives, semantics, scope, name, node, issues):
    if semantics == NATIVE:
        key = (scope, fold_name(name))
        if name == "":
            issues.append({"code": "EMPTY_NET_SYMBOL_NAME"})
    elif semantics == LEGACY087:
        key = ("", name)
    else:
        key = ("", fold_name(name))
    if key in representatives:
        dsu.union(representatives[key], node)
    else:
        representatives[key] = node


def _build_partial(doc):
    """Partition for a get_design payload: explicit wire attachments only."""
    dsu = _DSU()
    issues = list(doc.issues)
    pin_info, part_of = {}, {}
    pins = {}
    for part in doc.parts:
        for index, pin in enumerate(part.definition.pins):
            node = ("p", part.label, index)
            pins[(part.label, index)] = node
            pin_info[node] = (part.label, pin.id, part.label, index)
            part_of[_token(part.label, pin.id)] = part
            dsu.add(node)
    for wire in doc.wires:
        dsu.add(("w", wire.id))
        for end in wire.ends:
            if end.kind != "pin":
                continue
            node = pins.get((end.part, end.pin)) if isinstance(end.part, str) else None
            if node is None:
                if isinstance(end.part, str):
                    # Bound by the product but not listed in the payload: keep a
                    # token so the diff can report the unknown pin.
                    node = ("x", end.part, end.pin)
                    pin_info[node] = (end.part, str(end.pin), end.part, -1)
                    part_of[_token(end.part, str(end.pin))] = None
                    dsu.add(node)
                else:
                    issues.append({"code": "WIRE_BINDING_INVALID", "wire": wire.id})
                    continue
            dsu.union(("w", wire.id), node)

    named = {}
    for label in doc.labels:
        owner = doc.part(label.part)
        if owner is None or label.pin < 0 or label.pin >= len(owner.definition.pins):
            continue
        node = pins.get((owner.label, label.pin))
        if node is None:
            continue
        _add_named(dsu, named, NATIVE, label.scope, label.name, node, issues)
    return _collect(dsu, pin_info, part_of, doc, issues)


def _collect(dsu, pin_info, part_of, doc, issues):
    members = {}
    for node in dsu.parent:
        members.setdefault(dsu.find(node), []).append(node)
    conductors = []
    pin_to_key = {}
    for nodes in members.values():
        pins, wires = [], []
        for node in nodes:
            if node[0] in ("p", "x"):
                label, pin_id, part_key, pin_index = pin_info[node]
                pins.append((label, pin_id, part_key, pin_index))
            else:
                wires.append(node[1])
        pins.sort(key=lambda item: (str(item[0]), str(item[1])))
        wires.sort()
        tokens = [_token(item[0], item[1]) for item in pins]
        if pins:
            # Contract identity: lowest (part, pin) of the conductor.
            anchor = min(pins, key=lambda item: (str(item[2]), item[3]))
            key = f"pin:{anchor[2]}:{anchor[1]}"
        else:
            key = f"wire:{wires[0] if wires else -1}"
        conductor = Conductor(key=key, pins=tokens, wires=wires)
        conductors.append(conductor)
        for token in tokens:
            pin_to_key[token] = key
    conductors.sort(key=lambda c: c.key)
    _assign_names(doc, conductors, pin_to_key)
    return Partition(conductors=conductors, pin_to_key=pin_to_key, part_of=part_of,
                     coverage=doc.coverage, issues=issues)


def _assign_names(doc, conductors, pin_to_key):
    """Product naming: symbol name, else alphabetically-first label, else ``N<k>``.

    The partition itself never depends on a display name; this mirrors the
    documented ``netName`` rule (and the generated-name collision avoidance) so
    reports stay readable.
    """
    by_key = {conductor.key: conductor for conductor in conductors}
    symbol, labels = {}, {}
    for part in doc.parts:
        if part.definition.net_prop and part.definition.pins:
            token = _token(part.label, part.definition.pins[0].id)
            key = pin_to_key.get(token)
            if key is not None and key not in symbol:
                symbol[key] = part.prop(part.definition.net_prop)
    for label in doc.labels:
        owner = doc.part(label.part)
        if owner is None or label.pin < 0 or label.pin >= len(owner.definition.pins):
            continue
        key = pin_to_key.get(_token(owner.label, owner.definition.pins[label.pin].id))
        if key is not None and label.name:
            labels.setdefault(key, set()).add(label.name)
    taken = {fold_name(name) for name in symbol.values() if name}
    for names in labels.values():
        taken.update(fold_name(name) for name in names)
    generated = 1
    for key in sorted(by_key):
        conductor = by_key[key]
        if key in symbol and symbol[key]:
            conductor.name = symbol[key]
        elif labels.get(key):
            conductor.name = sorted(labels[key])[0]
        else:
            while True:
                candidate = f"N{generated}"
                generated += 1
                if fold_name(candidate) not in taken:
                    taken.add(fold_name(candidate))
                    conductor.name = candidate
                    break


def build_partition(document):
    """Build the conductor partition of a loaded oracle document."""
    if document.source_kind == "get_design":
        return _build_partial(document)
    return _build_full(document)


def oracle_partition(source, *, kind=None):
    document = load_document(source, kind=kind)
    return build_partition(document), document


# ---------------------------------------------------------------------------
# Product payloads (get_design nets / export netlist)
# ---------------------------------------------------------------------------

@dataclass
class ProductNet:
    name: str
    pins: list            # sorted "label.pin" tokens


@dataclass
class ProductPartition:
    kind: str             # "get_design" | "netlist"
    nets: list

    def pin_to_net(self):
        owner = {}
        duplicates = []
        for net in self.nets:
            for token in net.pins:
                if token in owner:
                    duplicates.append(token)
                owner[token] = net.name
        return owner, duplicates

    def all_pins(self):
        return {token for net in self.nets for token in net.pins}

    def to_json(self):
        return {"kind": self.kind,
                "nets": [{"name": net.name, "pins": net.pins} for net in self.nets]}


def _xml_nets(text):
    try:
        root = ET.fromstring(text)
    except ET.ParseError as exc:
        raise OracleError("NETLIST_INVALID", str(exc)) from None
    if root.tag != "netlist":
        raise OracleError("NETLIST_INVALID", f"root element is <{root.tag}>, not <netlist>")
    nets = []
    for element in root.findall("net"):
        pins = set()
        for connector in element.findall("connector"):
            pin_id = connector.get("id", "")
            part = connector.find("part")
            label = part.get("label") if part is not None else None
            if not label and part is not None:
                label = part.get("id")
            if label and pin_id:
                pins.add(_token(label, pin_id))
        nets.append(ProductNet(element.get("name", ""), sorted(pins)))
    return nets


def parse_product_payload(payload, *, kind=None):
    """Parse ``get_design``'s ``nets`` or an ``export`` netlist into nets."""
    if isinstance(payload, dict) and isinstance(payload.get("content"), str) and not payload.get("nets"):
        return parse_product_payload(payload["content"], kind=kind)
    if hasattr(payload, "read"):
        payload = payload.read()
    if isinstance(payload, bytes):
        payload = payload.decode("utf-8", "replace")
    if isinstance(payload, str):
        stripped = payload.lstrip()
        if stripped.startswith("<"):
            if kind not in (None, "netlist", "auto"):
                raise OracleError("PRODUCT_PAYLOAD_KIND_MISMATCH", f"wanted {kind}, got XML")
            return ProductPartition("netlist", _xml_nets(payload))
        try:
            payload = json.loads(payload)
        except json.JSONDecodeError as exc:
            raise OracleError("PRODUCT_PAYLOAD_INVALID", str(exc)) from None
    if isinstance(payload, list):
        payload = {"nets": payload}
    if not isinstance(payload, dict):
        raise OracleError("PRODUCT_PAYLOAD_INVALID", "not an object with nets")
    if isinstance(payload.get("content"), str) and "<netlist" in payload["content"]:
        return parse_product_payload(payload["content"], kind=kind)
    nets = payload.get("nets")
    if not isinstance(nets, list):
        raise OracleError("PRODUCT_PAYLOAD_INVALID", "no nets array")
    if kind not in (None, "get_design", "auto"):
        raise OracleError("PRODUCT_PAYLOAD_KIND_MISMATCH", f"wanted {kind}, got get_design nets")
    parsed = []
    for row in nets:
        if not isinstance(row, dict):
            raise OracleError("PRODUCT_PAYLOAD_INVALID", "net row is not an object")
        pins = set()
        for raw in row.get("pins") or []:
            token = _payload_token(raw)
            if token:
                pins.add(_token(*token))
        parsed.append(ProductNet(str(row.get("net", "")), sorted(pins)))
    return ProductPartition("get_design", parsed)


# ---------------------------------------------------------------------------
# Diff
# ---------------------------------------------------------------------------

def _eligible(partition, product_kind):
    """Pin tokens the product payload is contractually able to report."""
    def admitted(part):
        if part is None:
            return True
        if part.definition.is_breadboard:
            return False
        if product_kind == "netlist" and part.definition.net_prop:
            return False
        return True

    return {token for conductor in partition.conductors for token in conductor.pins
            if admitted(partition.part_of.get(token))}


def compare_partitions(partition, product, *, compare_explicit_only=False):
    """Diff an oracle partition against a product-produced partition.

    Rows are classified ``merged`` (product joins two or more oracle conductors),
    ``split`` (one oracle conductor is spread over several product nets),
    ``missing`` (oracle conductor the product omits) and ``added`` (product net
    the oracle cannot explain). A one-pin conductor is omitted by both payloads
    by contract and is reported separately, never as a failure.
    """
    comparable = partition.coverage.complete or compare_explicit_only
    eligible = _eligible(partition, product.kind)
    if not eligible and not partition.coverage.complete:
        # get_design partial: trust the explicit tokens that were rebuilt.
        eligible = {token for conductor in partition.conductors for token in conductor.pins}

    oracle_groups = []
    for conductor in partition.conductors:
        tokens = sorted(token for token in conductor.pins if token in eligible)
        if tokens:
            oracle_groups.append((conductor.key, tokens))
    token_group = {}
    for key, tokens in oracle_groups:
        for token in tokens:
            token_group[token] = key

    product_owner, duplicate_pins = product.pin_to_net()
    unknown = sorted({token for token in product.all_pins() if token not in partition.pin_to_key})

    rows = {"merged": [], "split": [], "missing": [], "added": [], "omitted": [],
            "unknown_pins": unknown, "duplicate_product_pins": sorted(set(duplicate_pins)),
            "unmatched_pins": []}

    group_nets = {}
    merged_keys = set()
    for net in product.nets:
        keys = sorted({token_group[token] for token in net.pins if token in token_group})
        if len(keys) > 1:
            merged_keys.update(keys)
            rows["merged"].append({"kind": "merged", "product_net": net.name,
                                   "oracle_conductors": keys, "pins": net.pins})
        elif not keys:
            rows["added"].append({"kind": "added", "product_net": net.name, "pins": net.pins})
        else:
            group_nets.setdefault(keys[0], []).append(net)

    for key, tokens in oracle_groups:
        if key in merged_keys:
            continue  # already reported as product-side merged conductors
        nets = group_nets.get(key, [])
        expected = len(tokens) >= 2
        if not nets:
            if expected:
                rows["missing"].append({"kind": "missing", "oracle_conductor": key, "pins": tokens})
            else:
                rows["omitted"].append({"kind": "omitted_by_contract", "oracle_conductor": key,
                                        "pins": tokens})
            continue
        if len(nets) > 1:
            rows["split"].append({"kind": "split", "oracle_conductor": key,
                                  "product_nets": [net.name for net in nets], "pins": tokens})
            continue
        net = nets[0]
        absent = [token for token in tokens if token not in product_owner]
        if absent:
            if expected:
                rows["split"].append({"kind": "split", "oracle_conductor": key,
                                      "product_nets": [net.name], "pins": tokens,
                                      "pins_absent_from_product": absent})
            else:
                rows["omitted"].append({"kind": "omitted_by_contract", "oracle_conductor": key,
                                        "pins": tokens})

    product_pins = product.all_pins()
    oracle_pins = {token for _, tokens in oracle_groups for token in tokens}
    rows["unmatched_pins"] = sorted(oracle_pins - product_pins)

    for name in ("merged", "split", "missing", "added", "omitted"):
        rows[name].sort(key=lambda row: (row.get("oracle_conductor", ""),
                                         row.get("product_net", ""), row.get("pins", [])))
    rows["known_product_net_count"] = len(product.nets)
    rows["oracle_conductor_count"] = len(oracle_groups)
    rows["comparable"] = comparable
    rows["matched"] = (comparable and not (rows["merged"] or rows["split"] or
                                           rows["missing"] or rows["added"] or
                                           rows["unknown_pins"] or rows["duplicate_product_pins"]))
    return rows


# ---------------------------------------------------------------------------
# High-level API and CLI
# ---------------------------------------------------------------------------

def verify(project, product, *, product_kind=None, project_kind=None):
    """One-shot: build the oracle partition and diff it against a product payload."""
    partition, document = oracle_partition(project, kind=project_kind)
    parsed = parse_product_payload(product, kind=product_kind)
    diff = compare_partitions(partition, parsed)
    return {"oracle": partition.to_json(),
            "product": parsed.to_json(),
            "diff": diff,
            "verdict": ("verifiable" if diff["comparable"] else "unverifiable") +
                       ("/matched" if diff["matched"] else "/differences")}


def _load_file(path):
    path = Path(path)
    try:
        return path.read_text(encoding="utf-8")
    except FileNotFoundError:
        raise OracleError("SOURCE_NOT_FOUND", str(path)) from None


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", help=".dez project file (oracle source)")
    parser.add_argument("--get-design", help="MCP get_design JSON payload (product answer)")
    parser.add_argument("--netlist", help="export netlist XML or its MCP JSON wrapper")
    parser.add_argument("--json", action="store_true", help="print the full JSON report")
    parser.add_argument("--out", help="write the JSON report here")
    args = parser.parse_args(argv)
    if not args.project and not args.get_design:
        parser.error("give --project (oracle source) and/or --get-design (product source)")
    try:
        project = args.project or args.get_design
        project_kind = "project" if args.project else "get_design"
        product, product_kind = None, None
        if args.netlist:
            product, product_kind = _load_file(args.netlist), "netlist"
        elif args.get_design and args.project:
            product, product_kind = _load_file(args.get_design), "get_design"
        partition, document = oracle_partition(project, kind=project_kind)
        report = {"oracle": partition.to_json(),
                  "issues": partition.issues,
                  "coverage": partition.coverage.to_json()}
        status = 0
        if product is not None:
            parsed = parse_product_payload(product, kind=product_kind)
            diff = compare_partitions(partition, parsed)
            report.update({"product": parsed.to_json(), "diff": diff})
            if not diff["comparable"]:
                status = 3
            elif not diff["matched"]:
                status = 1
        text = json.dumps(report, ensure_ascii=False, indent=2) + "\n"
        if args.out:
            Path(args.out).write_text(text, encoding="utf-8")
        if args.json or not args.out:
            sys.stdout.write(text)
        if product is not None:
            diff = report["diff"]
            print(f"oracle: {len(partition.conductors)} conductor(s); "
                  f"coverage {'complete' if partition.coverage.complete else 'partial'}; "
                  f"merged={len(diff['merged'])} split={len(diff['split'])} "
                  f"missing={len(diff['missing'])} added={len(diff['added'])}", file=sys.stderr)
        return status
    except OracleError as exc:
        print(f"oracle error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
