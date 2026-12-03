#!/usr/bin/env python3
"""Verify the T01 sample vectors without loading the app or accepting external files."""
import hashlib
import json
from pathlib import Path
import re


EXAMPLES = Path(__file__).resolve().parents[2] / "docs" / "contracts" / "examples"
REF_KEYS = ("kind", "id", "content_hash", "variant")
TOP_LEVEL_BOOKKEEPING = {"local_path", "installed_at", "cache", "content_hash"}
IDENTIFIER = re.compile(r"[a-z][a-z0-9_-]{0,95}\Z")
VIEWS = {"breadboard", "schematic", "pcb"}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def unique_object(items):
    obj = dict(items)
    check(len(obj) == len(items), "duplicate JSON object key")
    return obj


def read(name):
    def reject_constant(value):
        raise ValueError(f"non-JSON constant: {value}")

    return json.loads((EXAMPLES / name).read_text(encoding="utf-8"),
                      object_pairs_hook=unique_object, parse_constant=reject_constant)


def fixture_canonical(value):
    # This is only an oracle for the corpus, not a general RFC 8785 encoder or
    # product resource validator. Fail on numeric values outside its scope.
    if isinstance(value, dict):
        keys = sorted(value, key=lambda key: key.encode("utf-16-be"))
        return "{" + ",".join(fixture_canonical(k) + ":" + fixture_canonical(value[k])
                              for k in keys) + "}"
    if isinstance(value, list):
        return "[" + ",".join(map(fixture_canonical, value)) + "]"
    if type(value) is float:
        check(value in (0, 1e-7), "floating-point value outside fixture oracle")
        return "0" if value == 0 else "1e-7"
    if type(value) is int:
        check(abs(value) < 2**53, "integer outside exact JSON wire range")
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def descriptor_bytes(doc):
    return fixture_canonical({k: v for k, v in doc.items() if k not in TOP_LEVEL_BOOKKEEPING})


def digest(text):
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def ref_key(ref):
    check(set(ref) == set(REF_KEYS), "reference field mismatch")
    check(ref["kind"] == "component", "example expected a component reference")
    check(all(IDENTIFIER.fullmatch(ref[k]) for k in ("id", "variant")), "invalid reference ID")
    check(re.fullmatch(r"[0-9a-f]{64}", ref["content_hash"]), "invalid content hash")
    return tuple(ref[k] for k in REF_KEYS)


def closure(payload):
    rows = {}
    for row in payload["resources"]:
        check(set(row) == set(REF_KEYS) | {"document"}, "closure row shape mismatch")
        doc = row["document"]
        key = ref_key({k: row[k] for k in REF_KEYS})
        check(key not in rows, "duplicate closure row")
        check((doc["format"], doc["version"]) == ("ProtoVirtuo-part", 3), "wrong descriptor marker/version")
        check(doc["meta"]["id"] == row["id"], "descriptor ID does not match its reference")
        check(doc.get("variant", {}).get("id", "default") == row["variant"], "variant mismatch")
        check(digest(descriptor_bytes(doc)) == row["content_hash"], "descriptor hash mismatch")
        rows[key] = doc
    return rows


def check_circuit(circuit, rows, is_assembly):
    def object_id(item):
        key = item["local_id" if is_assembly else "id"]
        check((isinstance(key, str) and bool(key)) if is_assembly else
              (type(key) is int and 0 < key < 2**53), "invalid circuit object ID")
        return key

    parts, wires = {}, {}
    for part in circuit["parts"]:
        key = object_id(part)
        check(key not in parts, "duplicate part ID")
        pins = rows[ref_key(part["definition"])]["part"]["pins"]
        pin_ids = {pin["id"] for pin in pins}
        check(len(pin_ids) == len(pins) and all(isinstance(p, str) and p for p in pin_ids), "invalid pin IDs")
        parts[key] = pin_ids
        check(set(part["placement"]) == VIEWS, "example must illustrate all three placements")
    for wire in circuit["wires"]:
        key = object_id(wire)
        check(key not in wires and key not in parts, "duplicate wire/circuit ID")
        check(wire["view"] in VIEWS and len(wire["points"]) >= 2, "expected a wire with two endpoints")
        wires[key] = wire
        for end in (wire["from"], wire["to"]):
            check(end["pin"] in parts[end["part"]], "wire references an unknown stable pin")
    for port in circuit["ports"]:
        binding = port["binding"]
        if binding["kind"] == "pin":
            check(set(binding) == {"kind", "part", "pin"} and binding["pin"] in parts[binding["part"]],
                  "port references an unknown stable pin")
        else:
            check(set(binding) == {"kind", "wire", "end"} and binding["kind"] == "wire_end" and
                  binding["wire"] in wires and type(binding["end"]) is int and binding["end"] in (0, 1),
                  "port references an unknown wire endpoint")
    for label in circuit["named_nets"]:
        check(label["pin"] in parts[label["part"]] and label["name"], "invalid named pin label")
        scope = label["net_scope"]
        if scope["kind"] == "global":
            check(set(scope) == {"kind"}, "global scope must not carry an ID")
        else:
            check(set(scope) == {"kind", "id"} and scope["kind"] == "local" and
                  isinstance(scope["id"], str) and scope["id"], "invalid local scope")


def main():
    vector = read("hash-vector.json")
    canonical = descriptor_bytes(vector["descriptor"])
    check(canonical == vector["canonical_utf8"] and digest(canonical) == vector["sha256"],
          "canonicalization vector mismatch")

    project, catalog, assembly = map(read, ("project.v4.json", "catalog.v1.json", "assembly.v1.json"))
    check((project["format"], project["version"]) == ("ProtoVirtuo", 4), "wrong project format")
    for bundle, kind in ((catalog, "catalog"), (assembly, "assembly")):
        check((bundle["format"], bundle["version"], bundle["kind"]) == ("protovirtuo-bundle", 1, kind),
              "wrong bundle discriminator")
    check(set(map(ref_key, catalog["members"])) == set(closure(catalog)), "catalog closure mismatch")
    check_circuit(project, closure(project), is_assembly=False)
    check_circuit(assembly["assembly"], closure(assembly), is_assembly=True)
    check(project["parts"][0]["definition"] == catalog["members"][0] ==
          assembly["assembly"]["parts"][0]["definition"], "cross-payload reference differs")
    print("Contract example references, endpoints, scopes and canonical vector passed")


if __name__ == "__main__":
    main()
