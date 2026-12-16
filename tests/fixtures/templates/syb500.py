"""Check the 2,900-hole SYB-500 variant independently of the legacy fixture."""
import csv
import json
from pathlib import Path
import sys


def groups():
    for tile in range(1, 5):
        for row in range(1, 61):
            for side in ('jihgf', 'edcba'):
                yield [f'{tile}{letter}{row}' for letter in side]
        for side in 'ul':
            for start, end in [(1, 15), (16, 35), (36, 50)]:
                yield [f'{tile}{side}{i}' for i in range(start, end + 1)]
    for bus in range(1, 5):
        yield [f'P{bus}_{i}' for i in range(1, 26)]
    for clamp in ('J1R', 'J1B', 'J2R', 'J2B'):
        yield [clamp]


def verify(part):
    actual = part['buses'] + [[p] for p in part['isolated_pins']]
    expected = list(groups())
    assert len(actual) == len(expected) == 512
    assert sum(map(len, actual)) == 2904
    assert {frozenset(g) for g in actual} == {frozenset(g) for g in expected}
    assert {p['id'] for p in part['pins']} == {pin for g in expected for pin in g}
    assert len(part['pins']) == 2904


if __name__ == '__main__':
    root = Path(__file__).resolve().parents[3]
    part = json.loads((root / 'resources/templates/syb-500.pvtemplate').read_text())['part']
    verify(part)
    print('PASS 2900 sockets, 4 terminals, 512 isolated nets')
    if len(sys.argv) > 1:
        coords = {p['id']: p['breadboard'] for p in part['pins']}
        with open(sys.argv[1], 'w', encoding='utf-8-sig', newline='') as stream:
            writer = csv.writer(stream)
            writer.writerow(['孔号', 'X (mil)', 'Y (mil)', '模型网络', '组内参考孔',
                             '模型组内接点数', '实测通断（留空待测）', '备注'])
            for i, group in enumerate(groups(), 1):
                for pin in group:
                    writer.writerow([pin, *coords[pin], f'N{i:03}', group[0], len(group), '', ''])
