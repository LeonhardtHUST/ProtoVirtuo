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


def parse(text):
    def reject_constant(value):
        raise ValueError(f"non-JSON constant: {value}")

    return json.loads(text, object_pairs_hook=unique_object, parse_constant=reject_constant)


def read(name):
    return parse((EXAMPLES / name).read_text(encoding="utf-8"))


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
        check(doc["variant"]["id"] == row["variant"], "normalized descriptor variant mismatch")
        check(digest(descriptor_bytes(doc)) == row["content_hash"], "descriptor hash mismatch")
        rows[key] = doc
    return rows


def check_circuit(circuit, rows, is_assembly):
    collections = ("parts", "wires", "notes", "annotations", "junctions", "ports")
    objects, seen = {}, set()
    id_key = "local_id" if is_assembly else "id"
    for collection in collections:
        objects[collection] = {}
        for item in circuit[collection]:
            key = item[id_key]
            check((isinstance(key, str) and IDENTIFIER.fullmatch(key)) if is_assembly else
                  (type(key) is int and 0 < key <= 2147483646), "invalid circuit object ID")
            check(key not in seen, "duplicate circuit object ID")
            seen.add(key)
            objects[collection][key] = item

    def scoped_key(name, scope):
        trimmed = name.strip(" ")
        check(trimmed and len(trimmed.encode("utf-8")) <= 48 and
              all(ord(c) >= 32 and ord(c) != 127 for c in trimmed), "invalid named conductor")
        if scope["kind"] == "global":
            check(set(scope) == {"kind"}, "global scope must not carry an ID")
        else:
            check(set(scope) == {"kind", "id"} and scope["kind"] == "local" and
                  IDENTIFIER.fullmatch(scope["id"]), "invalid local scope")
        return scope["kind"], scope.get("id"), trimmed.translate(str.maketrans("ABCDEFGHIJKLMNOPQRSTUVWXYZ", "abcdefghijklmnopqrstuvwxyz"))

    parts, wires, junctions = {}, objects["wires"], objects["junctions"]
    symbols = set()
    for key, part in objects["parts"].items():
        definition = rows[ref_key(part["definition"])]["part"]
        pins = definition["pins"]
        pin_ids = {pin["id"] for pin in pins}
        check(len(pin_ids) == len(pins) and all(isinstance(p, str) and p for p in pin_ids), "invalid pin IDs")
        parts[key] = pin_ids
        check(set(part["placement"]) == set(definition["views"]) <= VIEWS, "fixture placement does not match present views")
        if "netProp" in definition:
            field = definition["netProp"]
            name = part["properties"].get(field, definition["properties"].get(field))
            symbols.add(scoped_key(name, part["net_scope"]))
    joins = {key: 0 for key in junctions}
    for wire in wires.values():
        view, points = wire["view"], wire["points"]
        check(view in VIEWS and len(points) >= 2, "expected a wire with two endpoints")
        for end, point in zip((wire["from"], wire["to"]), (points[0], points[-1])):
            if end is None:
                continue
            if end["kind"] == "pin":
                check(set(end) == {"kind", "part", "pin"} and end["pin"] in parts[end["part"]],
                      "wire references an unknown stable pin")
            else:
                check(set(end) == {"kind", "junction"} and end["kind"] == "junction", "bad wire attachment")
                j = junctions[end["junction"]]
                check(j["view"] == view and j["at"] == point, "junction does not coincide with the endpoint")
                joins[end["junction"]] += 1
    check(all(count >= 2 for count in joins.values()), "fixture junction must demonstrate a split conductor")
    for port in objects["ports"].values():
        binding = port["binding"]
        if binding["kind"] == "pin":
            check(set(binding) == {"kind", "part", "pin"} and binding["pin"] in parts[binding["part"]],
                  "port references an unknown stable pin")
        else:
            check(set(binding) == {"kind", "wire", "end"} and binding["kind"] == "wire_end" and
                  binding["wire"] in wires and type(binding["end"]) is int and binding["end"] in (0, 1),
                  "port references an unknown wire endpoint")
    labels, endpoints = set(), set()
    for label in circuit["named_nets"]:
        pin = (label["part"], label["pin"])
        check(pin[1] in parts[pin[0]] and pin not in endpoints, "invalid or duplicate named pin label")
        endpoints.add(pin)
        labels.add(scoped_key(label["name"], label["net_scope"]))
    if is_assembly:
        check(bool(symbols & labels) and bool(junctions), "assembly must exercise both scoped symbols and explicit joins")
    else:
        seen_instances, seen_members, owned_scopes = set(), set(), set()
        for instance in circuit["assembly_instances"]:
            key, members = instance["id"], instance["members"]
            check(type(key) is int and 0 < key <= 2147483646 and key not in seen_instances, "invalid instance ID")
            seen_instances.add(key)
            check(set(members) == set(collections), "missing member collection")
            for collection in collections:
                for member in members[collection]:
                    check(member in objects[collection] and member not in seen_members, "unknown or multiply assigned member")
                    seen_members.add(member)
            for scope in instance["scope_ids"]:
                check(IDENTIFIER.fullmatch(scope) and scope not in owned_scopes, "duplicate/invalid instance scope")
                owned_scopes.add(scope)
        check(bool(seen_members) and any(k[0] == "local" and k[1] in owned_scopes for k in labels),
              "project must show persisted membership and assigned local scope")


def check_template_vector():
    vector = read("template-normalization.json")
    source = vector["source_utf8"]
    check(digest(source) == vector["input_digest"], "source-byte digest mismatch")
    template = parse(source)
    part = template["part"]
    anchor = next(p for p in part["pins"] if p["id"] == template["grid"]["anchor_pin"])["breadboard"]
    check(anchor == [50, -25], "vector must exercise a nonzero signed phase")

    def shift(point):
        return [p - a for p, a in zip(point, anchor)]

    # Only the types and position fields used by this vector, not a product normalizer.
    for pin in part["pins"]:
        for view in part["views"]:
            pin[view] = shift(pin[view])
    for rect in part["graphics"]["breadboard"]:
        check(rect["k"] == "rect", "unexpected primitive in the template vector")
        rect.update(a=shift(rect["a"]), b=shift(rect["b"]))
    for region in template["regions"]:
        region["at"] = shift(region["at"])
    template.setdefault("variant", {}).setdefault("id", "default")
    normalized = descriptor_bytes(template)
    check(normalized == fixture_canonical(vector["normalized"]), "template normalization changed the wrong fields")
    check(digest(normalized) == vector["normalized_digest"] != vector["input_digest"], "normalized digest mismatch")


def check_receipt_vector():
    vector = read("operation-receipt.json")
    preimage, receipt = vector["digest_preimage"], vector["receipt"]
    fields = {"digest_version", "command", "scope", "expected_revision", "plan_id", "arguments"}
    check(set(preimage) == fields and preimage["digest_version"] == 1 and
          preimage["command"] == "library_commit_import" and preimage["plan_id"] and
          preimage["arguments"] == {}, "not a plan-only request")
    check(preimage["scope"]["domain"] == "library" and set(preimage["scope"]) == {"domain", "data_root_id"},
          "invalid structural operation scope")
    check(set(receipt) == {"receipt_version", "locator", "request_digest", "state", "changed",
                           "before_revision", "after_revision"}, "wrong v1 receipt field set")
    check(receipt["receipt_version"] == 1 and receipt["state"] == "unchanged" and receipt["changed"] is False and
          receipt["before_revision"] == receipt["after_revision"] == preimage["expected_revision"],
          "no-op receipt advanced the business revision")
    locator = receipt["locator"]
    check(set(locator) == {"scope", "operation_id"} and locator["scope"] == preimage["scope"] and
          locator["operation_id"], "receipt uses the wrong locator")
    canonical = fixture_canonical(preimage)
    check(canonical == vector["canonical_utf8"] and digest(canonical) == receipt["request_digest"],
          "operation digest mismatch")
    ids = vector["transport_ids"]
    check(len(ids) == 2 and ids[0] != ids[1], "fixture needs two distinct transport IDs")
    for transport_id in ids:
        envelope = {**preimage, "rpc_id": transport_id, "operation_id": locator["operation_id"]}
        projected = {k: envelope[k] for k in fields}
        check(digest(fixture_canonical(projected)) == receipt["request_digest"], "transport ID changed the digest")
    different = {**preimage, "expected_revision": preimage["expected_revision"] + 1}
    check(digest(fixture_canonical(different)) != receipt["request_digest"], "precondition omitted from digest")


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
    check_template_vector()
    check_receipt_vector()
    print("PASS: exact references, topology, source/descriptor hashes, and no-op replay vector")


if __name__ == "__main__":
    main()
