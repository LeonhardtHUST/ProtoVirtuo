# Web durable library — headless verification (T16)

The Web build keeps the user library (imported `.dezpart` part models, plus the
settings and autosave the app writes next to them) in **IndexedDB**. This
directory contains the verification that the durability contract actually holds
in a browser: the data is only reported as saved after the IndexedDB transaction
commits, a refused/failed commit is a typed error, and a reload in the same
browser context restores exactly what was committed.

| | |
| --- | --- |
| State machine (C++) | [`src/storage/web_storage.h`](../../src/storage/web_storage.h) |
| Build-slot TU | [`src/storage/web_storage.cpp`](../../src/storage/web_storage.cpp) |
| Platform half (page) | [`docs/app/loader.js`](../../docs/app/loader.js) |
| Wiring | [`src/web.cpp`](../../src/web.cpp) |

## Commands

```sh
# full: hermetic unit test, then the real browser run
tests/web_library/run.sh

# only one half
tests/web_library/run.sh --unit
tests/web_library/run.sh --browser

# direct, if you prefer
node tests/web_library/unit/loader_store_unit.mjs
node tests/web_library/run.mjs --build <build-dir> --evidence <dir>
```

Exit codes: `0` all checks pass, `1` a check failed, `2` environment blocked
(missing artifacts / no Chromium), `3` the wrapper could not find the Web build.

Environment:

| variable | default | meaning |
| --- | --- | --- |
| `PV_WEB_BUILD` | `<main-repo>/.agents/build/pv-t16-web` | directory with `designElectronics.{js,wasm,data}` |
| `PV_WEB_EVIDENCE` | `<main-repo>/.agents/evidence/protovirtuo/t16-web` | `result.json` + `screenshots/` |
| `CHROME_PATH` | auto-detect (`google-chrome`, `chromium`, …) | Chromium/Chrome executable |
| `NODE` | `node` | Node 22+ (the runner uses the built-in `WebSocket` for CDP) |
| `PV_WEB_DEADLINE_MS` | `240000` | hard ceiling for the whole browser run |
| `PV_WEB_KEEP` | unset | keep the scratch site/profile/port for inspection |

Building the artifacts (Emscripten, from the repository root):

```sh
source .agents/build/emsdk/emsdk_env.sh
emcmake cmake -S . -B .agents/build/pv-t16-web -DDE_VENDOR_SDL=ON -DCMAKE_BUILD_TYPE=Release
cmake --build .agents/build/pv-t16-web --parallel 3
```

## Guarantees added by the review fixes

* **Single-writer CAS:** the commit transaction reads the snapshot head in the
  same readwrite transaction and aborts with `STALE_GENERATION` when another tab
  committed first, so no tab can clear another tab's committed tree. The stale
  tab fails closed: the refusal writes nothing and stays failed until the page
  reloads onto the newer generation; there is no automatic rebase.
* **Fail-closed digest:** a snapshot written with a digest algorithm this page
  cannot recompute (an `http` library reopened over `https`) is refused with
  `DIGEST_UNSUPPORTED`; it is never materialised unverified.
* **Durable root identity at boot:** a fresh store publishes its root file with
  one boot flush (generation 0 -> 1), and the real browser check reloads without
  any user write and asserts the same root id.

## What is asserted (43 checks in the browser run, 12 in the unit run)

Browser (`run.mjs`), one isolated profile, one ephemeral HTTP port, one browser
process, a fresh scratch copy of the built site:

1. **boot** — the page mounts IndexedDB, writes the persisted tree into the
   virtual FS *before* `main()` runs, and the app reports a ready library root
   with a durable root id and a persistence mode (`persistent` / `best-effort`).
2. **embed** — the shared loader still starts the read-only viewer and mounts no
   store (`storage.state === "disabled"`).
3. **import** — a `.dezpart` imported through the real import entry point
   (`de_web_opened`, the same call the file picker makes) lands in
   `<data>/parts/`, and the flush receipt is `committed` only after IndexedDB
   committed; the run also reads IndexedDB **independently** and checks the
   manifest generation, digest and the part record.
4. **reload** — a same-context reload keeps the part, the generation and the
   digest, and the library root id survives.
5. **quota refusal** — an aborted transaction is `{state:"failed",
   saved:false, error.code:"QUOTA_EXCEEDED"}`, the generation does not advance,
   the store reports `flush-failed`, and IndexedDB is unchanged (verified by an
   independent read).
6. **retry** — the same tree commits after the refusal clears, and the file is
   materialised again after a reload.
7. **lost completion** — a completion that never arrives becomes
   `{state:"unknown", saved:false, error.code:"TIMED_OUT"}`, the generation does
   not advance, timeouts are counted separately from failures, and the store
   remains usable.
8. **persistence denied** — a context where `indexedDB.open` throws
   `SecurityError` (private mode / blocked storage) reports
   `PERSISTENCE_DENIED`, the app still starts, and a flush request never claims
   a save.
9. **download and reopen** — a real pointer click focuses the canvas, `Ctrl+S`
   downloads the project through the browser save path, and a fresh page reopens
   the downloaded file through the loader's `#src=` path with the same title and
   part count.

Unit (`unit/loader_store_unit.mjs`), Node `vm` with a fake FS, a fake IndexedDB
with real transaction/abort semantics and a fake Emscripten `Module`:

* mount populates the FS **before** `callMain()` and reports the persisted
  generation;
* missing IndexedDB → `PERSISTENCE_DENIED`, the app still starts;
* a snapshot whose digest does not match its manifest → `CORRUPT`, nothing
  materialised;
* a flush commits one transaction and reports files/bytes/digest;
* a quota abort commits **nothing** (manifest generation unchanged);
* a "reload" (second loader on the same database) restores the committed files;
* a completion that never arrives stays pending;
* published receipts drive the page state (`committed` → saved, `failed` → not).

## Isolation and evidence

* Every run uses `mkdtemp()`: a scratch site copy, a scratch Chrome
  `--user-data-dir`, and a scratch downloads directory. The HTTP server binds
  `127.0.0.1:0` (ephemeral port) and serves only the scratch copy, so
  `docs/app` is never modified and no fixed origin/profile is reused.
* `result.json` records the environment (uname, Node, Chrome version/UA, artifact
  sizes and SHA-256, served origin), every check with its detail, and the exit
  code. Screenshots are written next to it for visual evidence.
* Every CDP round-trip is bounded (`Connection.send` timeout), the whole run has a
  watchdog (`PV_WEB_DEADLINE_MS`) that kills the browser and fails the run, and
  page/browser/server teardown is bounded, so a wedged browser can never leave a
  process behind.
* Test-only failpoints mirror the native `StoreFault`:
  `DEWebStorage.fault.nextFlush = 'quota' | 'write-failed' | 'abort' | 'timeout'`
  and `fault.nextMount = 'mount-denied'`.

## Headless browser capability record and the fallback

`AGENTS.md` prefers the DSH `ego_browser` plugin for Web/WASM verification. The
capability check for this environment:

| probe | result |
| --- | --- |
| `ego_status` | available, `ego-linux` runtime, one-shot mode, Chrome `/usr/bin/google-chrome-stable` |
| `ego_doctor` | `headless override: yes (1)`, state dir `~/.local/state/ego-lite-linux`, task spaces 1 |
| headless navigation | `ego_navigate` opened the built page (`http://127.0.0.1:<port>/app/`), `ego_js` read the store report (`state: ready`, `generation: 0`, `root: /libsdl/designElectronics/designElectronics/library`), `ego_screenshot` saved `screenshots/07-ego-headless-boot.png` |

What ego_browser does **not** give this test: a checked-in, dependency-free
runner that a CI job (or any contributor) can execute without the DSH plugin, a
per-run isolated profile/port policy owned by the repository, HTTP request
interception for the download path, or IndexedDB verification from a second
page. The repository therefore keeps this Node + system-Chrome CDP runner as the
configured fallback: it talks to headless Chromium through the DevTools protocol
using only Node's built-in `WebSocket` (no npm packages, no browser downloads).
The ego pass above is recorded as supplementary evidence, not as a replacement.

## Manual reproduction (no automation)

1. Build the Web artifacts (commands above) and copy `designElectronics.js`,
   `.wasm`, `.data` next to `docs/app/index.html` and `docs/app/loader.js`
   (gitignored CI artifacts — do not commit them).
2. Serve the tree over `http://127.0.0.1:8000/` (a plain static server is
   enough; `localhost` is a secure context, so `crypto.subtle` is available).
3. Open `/app/`, use **File ▸ Import part** and pick
   `tests/web_library/fixtures/web-probe.dezpart`. The part appears under
   **Custom**.
4. In DevTools console:
   `Module.pvStore.info()` → `sync: "saved"`, `generation: 1`, a 64-hex digest;
   `JSON.parse(Module.ccall('de_web_storage_info','string',[],[])).storage.lastReceipt`
   → `state: "committed"`, `saved: true`.
5. Reload the page. **Custom** still lists *Web Probe*, and `info().generation`
   is still 1.
6. Force a failure: `Module.pvStore.fault.nextFlush = 'quota'`, then
   `Module.pvStore.flush('manual')` → receipt `state: "failed"`,
   `error.code: "QUOTA_EXCEEDED"`, `saved: false`, generation unchanged.
7. Block storage (e.g. Chrome DevTools ▸ Application ▸ Storage ▸ clear site data
   plus browser privacy mode) and reload: the page still renders, and
   `Module.pvStore.state === "refused"` with `error.code === "PERSISTENCE_DENIED"`.

## Known gaps / handoffs

* **Build system:** `src/storage/web_storage.cpp` is included from
  `src/web.cpp` (`#include "storage/web_storage.cpp"`) because `CMakeLists.txt`
  is outside T16's write lease and the Web target compiles a fixed source list.
  Adding `src/storage/web_storage.cpp` to `DE_SOURCES` (guarded by
  `if(EMSCRIPTEN)`) and dropping that include is a no-op refactor for the
  integrator; the file explains it.
* **Translations:** the storage failure toasts use plain English strings because
  `i18n/*.json` is outside this lease. They should become `tr("store.…")` keys
  in the translation pass.
* **IDBFS vs a custom IndexedDB bridge:** the page half writes the snapshot
  itself instead of using Emscripten's `IDBFS`. `-lidbfs.js` would be another
  route, but it needs a link-flag change in `CMakeLists.txt` (not leased here)
  and then the flush receipt would be `FS.syncfs` — the store's contract
  (mount state, generation, typed receipts) would stay the same.
* **True private-mode browsers:** Chromium headless has no "incognito blocks
  IndexedDB" behaviour to observe, so the refusal path is exercised by blocking
  `IDBFactory.prototype.open` (the same `SecurityError` a policy-blocked profile
  raises) plus the fault injection.
