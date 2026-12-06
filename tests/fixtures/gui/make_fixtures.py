#!/usr/bin/env python3
"""Regenerate the committed GUI interaction fixtures from repo-owned sources.

The fixtures are synthetic and derived from files already in the repository, so
they can be reproduced at any time:

  * ``invalid.pvbundle``          marker/version/kind only -> CLOSURE_REQUIRED
  * ``conflict-mini.pvtemplate``  resources/templates/mini.pvtemplate with a
                                  different ``/meta/name`` (same logical id, new
                                  content hash) -> RESOURCE_CONFLICT
  * ``catalog-gui.pvbundle``      a one-member catalog built from the shared
                                  docs project example's exact component row
  * ``project-offset.v4.json``    docs/contracts/examples/project.v4.json with
                                  every per-view placement shifted by
                                  [+5000, 0] mil

Run ``python3 tests/fixtures/gui/make_fixtures.py`` to rewrite them;
``--check`` verifies the committed bytes are current. ``tests/gui/run.py`` also
re-derives every fixture's provenance on each run, so a drift fails the suite.
"""

import argparse
import json
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
DOCS_PROJECT = REPO / "docs" / "contracts" / "examples" / "project.v4.json"
BUILTIN_MINI = REPO / "resources" / "templates" / "mini.pvtemplate"
PROJECT_PLACEMENT_OFFSET = 5000


def invalid_bundle():
    return {"format": "protovirtuo-bundle", "version": 1, "kind": "catalog"}


def conflict_template():
    document = json.loads(BUILTIN_MINI.read_text(encoding="utf-8"))
    document["meta"]["name"] = "Conflicting Mini"
    return document


def catalog_bundle():
    project = json.loads(DOCS_PROJECT.read_text(encoding="utf-8"))
    row = project["resources"][0]
    reference = {"kind": row["kind"], "id": row["id"],
                 "content_hash": row["content_hash"], "variant": row["variant"]}
    return {
        "format": "protovirtuo-bundle",
        "version": 1,
        "kind": "catalog",
        "meta": {"id": "gui-demo-catalog", "name": "GUI demo catalog", "version": "1"},
        "members": [dict(reference)],
        "resources": [dict(reference, document=row["document"])],
    }


def project_offset():
    document = json.loads(DOCS_PROJECT.read_text(encoding="utf-8"))
    for part in document["parts"]:
        for pose in part["placement"].values():
            pose["at"] = [pose["at"][0] + PROJECT_PLACEMENT_OFFSET, pose["at"][1]]
    return document


FIXTURES = {
    "invalid.pvbundle": (invalid_bundle, True),
    "conflict-mini.pvtemplate": (conflict_template, True),
    "catalog-gui.pvbundle": (catalog_bundle, True),
    "project-offset.v4.json": (project_offset, False),
}


def render(document, compact):
    if compact:
        return json.dumps(document, separators=(",", ":"), ensure_ascii=False)
    return json.dumps(document, indent=2, ensure_ascii=False) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify the committed fixtures instead of writing them")
    args = parser.parse_args()
    failures = 0
    for name, (builder, compact) in FIXTURES.items():
        path = HERE / name
        expected = render(builder(), compact)
        if args.check:
            current = path.read_text(encoding="utf-8") if path.is_file() else None
            if current != expected:
                print(f"STALE {name}: run make_fixtures.py to regenerate")
                failures += 1
            else:
                print(f"OK    {name} ({len(expected.encode('utf-8'))} bytes)")
            continue
        path.write_text(expected, encoding="utf-8")
        print(f"wrote {name} ({len(expected.encode('utf-8'))} bytes)")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
