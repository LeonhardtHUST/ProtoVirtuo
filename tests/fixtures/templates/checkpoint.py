import json
import pathlib
import subprocess
import sys
from syb500 import verify as verify_syb500

root = pathlib.Path(__file__).resolve().parents[3]
manifest = json.loads((root / 'resources/templates/manifest.json').read_text())
golden = {'mini': 'mini', 'half-plus': 'half+', 'full-plus': 'full+', 'syb-500': 'hust-eic-lesson'}
total = 0
for row in manifest['templates']:
    name = row['id']
    expected = json.loads((root / 'tests/baseline/templates' / (golden[name] + '.json')).read_text())
    asset = root / 'resources/templates' / row['file']
    original = json.loads(asset.read_text())
    normalized = json.loads(subprocess.check_output([sys.argv[1], str(asset)]))
    raw = expected['pins']
    pins = normalized['part']['pins']
    if name == 'syb-500':
        verify_syb500(normalized['part'])
        # Keep the historical fixture immutable. All old tile IDs and buses remain,
        # but the new board stands vertically with every sixth rail socket absent.
        coords = {p['id']: p['breadboard'] for p in pins}
        assert len(pins) == len(coords) == 2904
        for pin in raw:
            code = pin['id']
            tile, letter, i = int(code[0]) - 1, code[1], int(code[2:]) - 1
            x = 'jihgf--edcba'.find(letter)
            y = i
            if letter in 'ul':
                x = -2 if letter == 'u' else 13
                y += i // 5
            assert coords[code] == [1800 * tile + x * 100, y * 100]
        strip = [[f'P{bus}_{i}' for i in range(1, 26)] for bus in range(1, 5)]
        assert normalized['part']['buses'] == expected['buses'] + strip
        assert normalized['part']['isolated_pins'] == ['J1R', 'J1B', 'J2R', 'J2B']
        assert original['grid']['anchor_pin'] == '1j1'
        total += len(pins)
        print(name, len(pins), 'vertical tile geometry, buses and clamps PASS')
        continue
    assert len(raw) == len(pins)
    assert normalized['part']['buses'] == expected['buses']
    assert original['grid']['anchor_pin'] == raw[0]['id']
    anchor = raw[0]['breadboard']
    for a, b in zip(raw, pins):
        assert a['id'] == b['id']
        assert b['breadboard'] == [a['breadboard'][i] - anchor[i] for i in range(2)]
    total += len(raw)
    print(name, len(raw), 'ordered pins, coordinates and buses PASS')
assert total == 4304
print('total', total, 'PASS')
