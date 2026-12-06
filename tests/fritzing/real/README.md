# Real community Fritzing parts

A network test (not part of ctest) that samples real `.fzp` files from
[fritzing/fritzing-parts](https://github.com/fritzing/fritzing-parts) (CC BY-SA 3.0),
builds a `.fzpz` per part in a temp directory, imports it with
`--import-fritzing` and writes `report.md`.

```sh
git clone --depth 1 --filter=blob:none --no-checkout \
    https://github.com/fritzing/fritzing-parts.git /tmp/fzp-parts
python3 -B tests/fritzing/real/fetch_and_report.py \
    --parts /tmp/fzp-parts --binary build/designElectronics
```

Fixtures are not committed (the source is CC BY-SA and the script fetches on
demand); only the script and the latest report live here. The script is a
regression aid: when a real part starts failing, the report table names it and
the parser warnings land in the same row.
