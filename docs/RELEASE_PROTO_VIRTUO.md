# ProtoVirtuo release procedure (authorization-gated)

This document records how a release would be produced and what is **deliberately not executed**
in this session. Remote rename, push, tag, Pages migration, package publication and updater
activation require an explicit, separate authorization from the repository owner; nothing here
was run against a remote.

## 1. Scope gates

| Step | Required authorization | State in this session |
| --- | --- | --- |
| Build and test locally | none (already granted) | **DONE** — local package + self-test |
| Create a local package | none (already granted) | **DONE** — historical local artifact `designElectronics-Linux-x86_64-local.tar.gz` (kept under its recorded name; later local packages use `ProtoVirtuo-*`), SHA-256 `0714d70eab0aa26e335391357ec5114513655b75509a1bab8cb5ddfb4188a4ab` (binary SHA-256 `72134a069f4f6fb340e7bcc7ef70b3d1f6c447501a89576e363b7db973a0d9f8`) |
| Push a branch or tag | explicit remote authorization | **DONE** — `feat-protovirtuo` pushed, `main` fast-forwarded, tag `v0.9.0` pushed (2026-12-06) |
| Rename the GitHub repository / Pages paths | explicit remote authorization | **DONE** — renamed to `LeonhardtHUST/ProtoVirtuo`; Pages live at `/ProtoVirtuo/` (HTTP 200) |
| Publish a GitHub Release / upload assets | explicit release authorization | **DONE** — [v0.9.0](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/tag/v0.9.0) with three platform assets; **[v0.9.1](https://github.com/LeonhardtHUST/ProtoVirtuo/releases/tag/v0.9.1)** (2026-12-06, tag on `b22a9e7`) likewise has three platform assets |
| Dependabot/Actions updater | plan's "updater" is Dependabot | Config on `main`; the weekly run has not fired yet and alerts are disabled — evidence pending |
| Migrate release asset names to ProtoVirtuo | explicit release authorization | **DONE (full)** — CI publishes `ProtoVirtuo-*`; v0.9.0/v0.9.1/v1.0.0 assets were renamed to `ProtoVirtuo-*` with identical bytes; only pre-rename 0.8.x history keeps old names |

## 2. Local release-candidate procedure (verified)

```bash
# 1. Native build and full regression (WSL2 Linux, SDL3 3.4.20 + SDL3_ttf 3.2.2 prefix)
cmake -S . -B build -DCMAKE_PREFIX_PATH=<sdl-prefix> -DCMAKE_DISABLE_FIND_PACKAGE_CURL=TRUE
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure          # 14/14 in the recorded run

# 2. Contract/harness oracles
PV_TEST_BINARY=$PWD/build/designElectronics python3 -B -m unittest discover -s tests/harness -p 'test_*.py'
python3 -B tests/harness/gate_resources_probe.py $PWD/build/designElectronics /tmp/g2-g3

# 3. Package (keep the pre-rename artifact name until the authorized migration)
mkdir -p pkg/assets && cp build/designElectronics pkg/ && cp -a assets/fonts pkg/assets/
tar -C pkg -czf ProtoVirtuo-Linux-x86_64-local.tar.gz .

# 4. Package smoke test on an isolated data root
TMP=$(mktemp -d); mkdir -p "$TMP"/{data,config,cache,runtime,history,parts,live,pv,tmp,work}
chmod 700 "$TMP/runtime"
env -u DISPLAY -u WAYLAND_DISPLAY -u XAUTHORITY \
  XDG_DATA_HOME="$TMP/data" XDG_CONFIG_HOME="$TMP/config" XDG_CACHE_HOME="$TMP/cache" \
  XDG_RUNTIME_DIR="$TMP/runtime" TMPDIR="$TMP/tmp" DE_HISTORY_DIR="$TMP/history" \
  DE_PARTS_DIR="$TMP/parts" DE_LIVE_DIR="$TMP/live" DE_NO_LIVE=1 PV_DATA_DIR="$TMP/pv" \
  SDL_VIDEO_DRIVER=dummy ./pkg/designElectronics --selftest

# 5. Web artifacts (Emscripten SDK required; local SDK was 7.0.3)
emcmake cmake -S . -B build-web -DDE_VENDOR_SDL=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-web --parallel 3
PV_WEB_BUILD=$PWD/build-web node tests/web_library/run.mjs   # 43/43
```

Recorded result: package self-test exit 0, `All tests passed.`; evidence in
`.agents/evidence/protovirtuo/local-release-Dx3t/` and [final report](verification/final-report.md).

## 3. Remote release procedure (EXECUTED 2026-12-06 under owner authorization)

1. Confirm the authorization scope in writing: repository rename target, Pages base path, release
   tag, asset names, updater keys.
2. Apply the source/bundle-id rename and `serverInfo`/bridge identity change from
   [BRAND_RENAME](BRAND_RENAME.md) § (c); do not touch the frozen MCP tool names, protocol version,
   legacy format markers or `DE_*`/`PV_*` env vars.
3. Push the branch, run the Linux/macOS/Windows CI matrix plus the Xvfb GUI and MCP harness gates,
   and download the CI-built artifacts.
4. Create the tag and release with the CI artifacts; publish the Web artifacts and update the Pages
   base path.
5. Enable the updater only after the signing keys and feed are confirmed; record updater logs and
   rollback instructions.
6. Re-run `docs/verification/acceptance-matrix.md` against the published artifacts and replace the
   local-artifact evidence paths with the CI URLs.

## 4. Rollback and compatibility

- The **legacy application id, data directory, format markers and MCP tool names remain valid**;
  the rename must keep reading old `.dez` files and old library roots.
- The release must keep the previous tag's download URLs alive with redirects or aliases until a
  deprecation note ships.
- If a release is aborted after a partial rename, revert the repository name first, then the Pages
  base path; local data is unaffected because the durable roots keep their existing names.

## 5. What this session did not do

Executed: repository rename to `LeonhardtHUST/ProtoVirtuo`, `feat-protovirtuo` push, `main`
fast-forward, tag `v0.9.0`, GitHub Release with the three platform packages, and the Pages
deployment.

**v0.9.1 (2026-12-07):** tag `v0.9.1` points at `b22a9e7`, which is `edb3451` (CI pinned to
SDL `release-3.4.20` + SDL_ttf `release-3.2.2`, fixing the macOS `SDL_cocoamouse.m` build) plus
the version bump to 0.9.1 (`kAppVersion`, CMake project version). The tag build
(`47683085029`) passed on all three platforms and published three assets; the downloaded Linux
package passes `--selftest` and writes `"app": "ProtoVirtuo 0.9.1"`. The tag was moved once
from `211487a` because that commit still reported 0.9.0. CI now tracks SDL `release-3.4.22`
(the latest stable tag; `release-3.4.x` tip 3.4.23-dev had the regression). Verified: [URL checks](../../../evidence/protovirtuo/t19-release-Azhi/urls.txt) (Pages `/`, `/app/`, `/zh/` and the release page
all HTTP 200) and a downloaded Linux asset that unpacks and passes `--selftest`
([check](../../../evidence/protovirtuo/t19-release-Azhi/selftest.log)). Not executed: Dependabot's scheduled updater run (weekly schedule,
alerts disabled) and any asset renaming (deliberately deferred for link compatibility).
