#!/usr/bin/env python3
"""Compare a fresh probe capture with the committed 0.8.7 board goldens."""
import argparse
import hashlib
import json
from pathlib import Path

p = argparse.ArgumentParser(description=__doc__)
p.add_argument('capture', type=Path)
p.add_argument('--goldens', type=Path, default=Path(__file__).resolve().parent / 'templates')
a = p.parse_args()
for name in ('mini', 'half+', 'full+', 'hust-eic-lesson'):
    fname = name + '.json'
    expected = json.loads((a.goldens / fname).read_bytes())
    actual = json.loads((a.capture / fname).read_bytes())
    if expected != actual:
        raise SystemExit(f'{fname}: generated definition differs from legacy golden')
    digest = hashlib.sha256((a.capture / fname).read_bytes()).hexdigest()
    print(f'{fname}: definition matches; capture sha256={digest}')
