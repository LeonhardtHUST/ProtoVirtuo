# Dependency sources and update boundaries

Status: introduced by T02 (ProtoVirtuo). This file inventories the dependencies
that actually build, test and ship designElectronics, records where each one
comes from, and states which of them automated update tooling can and cannot
manage.

The inventory reflects the repository at T02 (`work/pv-t02`), based on the
files in this tree: `CMakeLists.txt`, `.github/workflows/*.yml`,
`third_party/VERSIONS.txt`, `THIRD_PARTY_NOTICES.md`, `docs/BUILDING.md`,
`docs/NGSPICE.md`, `tests/`, `tools/` and `docs/app`/`docs/embed`.

## 1. Update policy: GitHub Actions only

`.github/dependabot.yml` enables exactly one ecosystem:
`github-actions`, directory `/`, weekly on Monday 09:00 Asia/Shanghai.
Minor and patch action bumps are grouped into one PR; major bumps open
separate PRs; at most 5 PRs are open at a time; commits use the
`chore(deps)` prefix.

This is deliberate. Dependabot's Actions updater reads `uses:` references in
`.github/workflows/` (and any future `.github/actions/` composite actions).
The repository has no C++ package-manager manifest (`vcpkg.json`,
`conanfile.*`), no Python requirements file, no `package.json` and no
`pyproject.toml`. Configuring an ecosystem for a manifest the repository does
not use would not manage anything real.

**Not covered by Dependabot:**

- SDL3 and SDL3_ttf cloned by the workflows with shell `git clone` at build
  time.
- The C/C++ sources vendored under `third_party/` (libwebp, stb, NanoSVG,
  minih264, minimp4) and the bundled fonts.
- System packages and toolchain: libcurl, ngspice, CMake, the C/C++ compiler,
  Ninja, and the GitHub-hosted runner images.
- The Emscripten SDK version (`version: 5.0.7` in `pages.yml`). Dependabot can
  bump the `mymindstorm/setup-emsdk` action ref, not the SDK version passed to
  it.
- Python test/tool scripts, which use the standard library only.

Updating the entries above is a manual, reviewed change. Release and tag
publication remains a separate authorized step; Dependabot does not publish
releases.

## 2. GitHub Actions (updater-covered)

`uses:` references present in this tree:

| Workflow | Action ref | Pin style |
| --- | --- | --- |
| `build.yml` | `actions/checkout@v4` | major tag |
| `build.yml` | `actions/upload-artifact@v4` | major tag |
| `build.yml` (release job) | `actions/checkout@v4` | major tag |
| `build.yml` (release job) | `actions/download-artifact@v4` | major tag |
| `cla.yml` | `contributor-assistant/github-action@ca4a40a7d1004f18d9960b404b97e5f30a505a08` | full commit SHA (`# v2.6.1`) |
| `pages.yml` | `actions/checkout@v4` | major tag |
| `pages.yml` | `mymindstorm/setup-emsdk@v14` | major tag |
| `pages.yml` | `actions/configure-pages@v5` | major tag |
| `pages.yml` | `actions/upload-pages-artifact@v3` | major tag |
| `pages.yml` | `actions/deploy-pages@v4` | major tag |

Update method: Dependabot opens the PR; review the diff, let the existing
`build.yml` PR run (build, `--selftest`, translation check, MCP/agent-bridge/
attach smoke, share-link and GitHub-mock tests) exercise it, then merge.
For the SHA-pinned CLA action, Dependabot updates the pinned SHA; confirm the
trailing version comment and keep the SHA pin when merging. `pages.yml` runs
only on `push` to `main` and `workflow_dispatch`, so a Pages action bump is not
fully exercised until after merge; run the Pages workflow manually when the
change touches the Web build path.

The CLA workflow already allowlists `dependabot[bot]`, so no extra approval or
CLA signature flow is added for these PRs. Do not add auto-merge: action bumps
still go through the normal review and CI gate.

## 3. Build-time cloned sources (not covered)

### SDL3

- Source (CI build and Pages workflows; `docs/BUILDING.md` documents the same
  clone for local vendored builds):
  ```sh
  git clone --depth 1 -b release-3.4.x https://github.com/libsdl-org/SDL.git external/SDL
  ```
- Consumed by: `CMakeLists.txt` via `DE_VENDOR_SDL=ON` /
  `ANDROID` / `IOS` / `EMSCRIPTEN`. Desktop builds may instead use system
  packages (`find_package(SDL3)`).
- Version: the clone tracks the floating `release-3.4.x` branch.
  `THIRD_PARTY_NOTICES.md` records SDL 3.4.20 as the version shipped at the
  time of writing; that is informational, not a pin.
- Update method: bump the branch or replace it with a tag/commit in
  `build.yml`, `pages.yml` and `docs/BUILDING.md` together, refresh
  `THIRD_PARTY_NOTICES.md`, then rebuild all three desktop targets and the Web
  build. A temporary validation pin is a small revertible change; moving to a
  submodule or vcpkg needs separate design and full-platform validation.

### SDL3_ttf

- Source (CI and docs):
  ```sh
  git clone --depth 1 --recursive -b release-3.2.x https://github.com/libsdl-org/SDL_ttf.git external/SDL_ttf
  ```
  It recursively pulls its own dependencies; those are outside this
  repository's manifests.
- Version: floating `release-3.2.x`; notices record SDL_ttf 3.2.2 at the time
  of writing.
- Update method: same coordinated branch/tag bump as SDL3, plus a font
  rendering check (the app ships Sarasa Gothic SC and JetBrains Maple Mono).

## 4. Vendored C/C++ sources (not covered)

Recorded by `third_party/VERSIONS.txt`; licenses are in
`THIRD_PARTY_NOTICES.md` and beside each source tree.

| Dependency | Version / revision | Location | Update method |
| --- | --- | --- | --- |
| libwebp | 1.5.0 (decoder subset: `src/dec`, `src/dsp`, `src/utils`, `src/webp`) | `third_party/libwebp` | Replace the copied subset from the upstream release, update `VERSIONS.txt` and the notice, then re-run image/WebP tests on desktop and Web. Only the decoder subset is compiled (`CMakeLists.txt` `de_webp`). |
| stb_image | v2.31, commit `78770d85c4d94787a56c7859017da963bc4f3439` | `third_party/stb/stb_image.h` | Re-copy the header, update `VERSIONS.txt`, re-run image tests. |
| stb_image_write | v1.17, same commit | `third_party/stb/stb_image_write.h` | Same as stb_image. |
| stb_image_resize2 | v2.18 (`deprecated/` in upstream), same commit | `third_party/stb/stb_image_resize2.h` | Same as stb_image; this upstream path is deprecated, so track the replacement deliberately. |
| NanoSVG + NanoSVGrast | commit `239e102ec2c691f2902e20ace2ed36ee4a35cfe6` (2026-07-09) | `third_party/nanosvg` | Re-copy `nanosvg.h` and `nanosvgrast.h`, update `VERSIONS.txt`, re-run SVG/icon tests. |
| minih264 | commit `b0baea7a80ef9d12da97301dd1099b8791b5ba43` (2020-12-10) | `third_party/minih264` | Re-copy the encoder header, update `VERSIONS.txt`, re-run video/H.264 export tests. |
| minimp4 | commit `2a3014a7753cfcba4442adeb469431967238fe6a` (2026-09-25) | `third_party/minimp4` | Re-copy the header, update `VERSIONS.txt`, re-run video/MP4 tests. |

These are source snapshots, not manifest-managed packages. The Actions updater
does not see them, and no vcpkg/conan manifest exists that could.

### Fonts

| Dependency | Version / source | Location | Update method |
| --- | --- | --- | --- |
| Sarasa Gothic SC | SIL OFL 1.1, `assets/fonts/SarasaGothicSC-Regular.ttf` | `assets/fonts` | Replace the font and its OFL text, keep the notice, re-run text rendering/translation checks. |
| JetBrains Maple Mono | SIL OFL 1.1, `assets/fonts/JetBrainsMapleMono-Regular.ttf` | `assets/fonts` | Same as Sarasa Gothic SC. |

Fonts are binary assets without an upstream manifest in this repository, so
they are also outside Dependabot coverage.

## 5. System, toolchain and optional runtime dependencies (not covered)

| Dependency | Source | Required? | Update / validation method |
| --- | --- | --- | --- |
| libcurl | System package; `find_package(CURL QUIET)` in `CMakeLists.txt`; CI installs `libcurl4-openssl-dev` on Linux. | Optional on desktop; absent disables GitHub sync, local history still works. | Bump through the OS package/vcpkg/SDK manager, rebuild, re-run the GitHub-sync mock test (`tests/github_mock_test.py`) and a real sync check where credentials are available. |
| ngspice (libngspice) | Loaded at runtime by `src/ngspice_backend.cpp`; not linked and no headers required. CI installs `libngspice0` on Linux for `--spice-xcheck`; `docs/NGSPICE.md` records local ngspice 47. | Optional; absence is reported as `SPICE: SKIP` in self-test. | Install the intended system library, set `DE_NGSPICE_LIB` when needed, re-run `--spice-xcheck` and `tools/check_xcheck.py`; refresh the version/SHA notes in `docs/NGSPICE.md`. |
| Emscripten SDK | `mymindstorm/setup-emsdk@v14` with `version: 5.0.7` in `pages.yml`. | Required for the Web/WASM build. | Dependabot can bump the action ref only. Bump `version:` manually, rebuild the Web artifacts, and verify `docs/app` + `docs/embed` pages and the generated `.js`/`.wasm`/`.data`. |
| CMake | `cmake_minimum_required(VERSION 3.20)`; system package. | Required. | Managed by the OS/runner image; raise the minimum only with a compatibility review. |
| C/C++ toolchain, Ninja | System packages / runner images. | Required. | Managed by the OS/runner image; validated by the normal build matrix. |
| GitHub-hosted runner images | `macos-15`, `windows-2022`, `ubuntu-22.04`, `ubuntu-latest`. | Required by CI. | Managed by GitHub, not by this repository. Changes surface as image updates; keep the matrix explicit and watch CI for drift. |
| Python interpreter | System `python3`; test/tool scripts import the standard library only. | Required for the Python-based checks on macOS/Linux; the Windows runner has no `python3` on PATH, so those steps are skipped there. | Managed by the runner image. There is no `requirements.txt`; do not add a pip ecosystem until a real third-party import exists. |

## 6. Web and CI boundaries

- The Web app is this same C++ codebase compiled with Emscripten, plus
  first-party static files in `docs/app` (`index.html`, `loader.js`) and
  `docs/embed`. There is no npm/JS dependency graph to update.
- `docs/app` receives generated build outputs (`designElectronics.js`, `.wasm`,
  `.data`) from the Pages job at build time; they are not committed package
  inputs. Regenerate them through `pages.yml` instead of editing them.
- CI fetches SDL/SDL_ttf, installs apt packages and downloads Actions at run
  time. Dependabot only updates the `uses:` refs; it does not pin or verify
  the cloned branches or apt package versions.
- The CLA action is the only SHA-pinned action. Keep the pin when merging its
  Dependabot PR; the allowlist already includes `dependabot[bot]`.

## 7. Release-side checklist for real updater evidence (T19)

T02 only adds and parses the configuration. It does not enable, trigger or
prove Dependabot on the default branch, and it does not make network calls,
push, tag or publish. T19 must collect the following on the real repository:

1. **Land the config on the default branch.** Record the merged commit SHA of
   `.github/dependabot.yml` and confirm the default branch is the one
   Dependabot reads (no `target-branch` override here).
2. **Confirm Dependabot version updates are enabled** for the repository
   (Insights → Dependency graph → Dependabot), and that the config file is
   listed without parse errors.
3. **Capture the updater log.** Open the Dependabot "Last checked" entry and
   save the job log showing the config was parsed and the action ecosystem was
   checked. A YAML parse alone is not updater evidence.
4. **If an update PR appears:** verify it changes only `uses:` refs (and the
   version comment for the SHA-pinned CLA action), that the CLA check passes
   through the existing `dependabot[bot]` allowlist, and that the PR's
   `build.yml` run is green before merge. For Pages-only action bumps, run the
   Pages workflow manually after merge.
5. **If no update PR appears:** save the successful "checked, no updates"
   evidence with its timestamp and the config commit. Absence of a PR is a
   valid result; absence of a check log is not.
6. **Do not auto-merge and do not publish.** Action bumps follow normal review;
   releases remain tag/authorization driven.
7. **Record rollback:** revert the config commit (or restore the previous
   `uses:` refs) if updater behavior is wrong; no production data is involved.

## 8. Validation performed for T02

- YAML parsed with Python + PyYAML (`yaml.safe_load`, plus a duplicate-key
  loader), then shape-checked: `version: 2`, exactly one `github-actions`
  update, `directory: "/"`, weekly Monday 09:00 Asia/Shanghai (resolved with
  `zoneinfo`), 5-PR limit, minor/patch grouping, `chore(deps)` prefix.
- Every `uses:` ref in `.github/workflows/*.yml` was cross-checked against
  section 2, and every vendored directory/version token in
  `third_party/VERSIONS.txt` against section 4.
- SDL/SDL_ttf branch names, `THIRD_PARTY_NOTICES.md` versions, the Emscripten
  `5.0.7` pin and the ngspice 47 notes were checked against their source files.
- `git diff --check` for whitespace errors; `git status` confirmed only the two
  T02-leased paths changed.
- Available tools at validation time: Python 3 + PyYAML 6.0.1. `yamllint`,
  `actionlint` and Ruby were not installed, so no linter-level or
  Actions-schema check was run locally. Network access was not used.
