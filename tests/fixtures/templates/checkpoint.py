import json
import pathlib
import subprocess
import sys

root = pathlib.Path(__file__).resolve().parents[3]
manifest = json.loads((root / 'resources/templates/manifest.json').read_text())
golden = {'mini': 'mini', 'half-plus': 'half+', 'full-plus': 'full+', 'hust-eic-lesson': 'hust-eic-lesson'}
total = 0
for row in manifest['templates']:
    name = row['id']
    expected = json.loads((root / 'tests/baseline/templates' / (golden[name] + '.json')).read_text())
    asset = root / 'resources/templates' / row['file']
    original = json.loads(asset.read_text())
    normalized = json.loads(subprocess.check_output([sys.argv[1], str(asset)]))
    raw = expected['pins']
    pins = normalized['part']['pins']
    assert len(raw) == len(pins)
    assert normalized['part']['buses'] == expected['buses']
    assert original['grid']['anchor_pin'] == raw[0]['id']
    anchor = raw[0]['breadboard']
    for a, b in zip(raw, pins):
        assert a['id'] == b['id']
        assert b['breadboard'] == [a['breadboard'][i] - anchor[i] for i in range(2)]
    total += len(raw)
    print(name, len(raw), 'ordered pins, coordinates and buses PASS')
assert total == 4200
print('total', total, 'PASS')
