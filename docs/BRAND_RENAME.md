# ProtoVirtuo brand rename inventory

Status: **first, non-remote slice implemented on branch `work/pv-t15` (base
`fc28e1d`)**. This document is the evidence-backed rename map for T15. It records
what changed, what must *not* change yet, and what needs a separately authorized
remote migration (T19).

Scope of this slice: display names only (docs, README, platform launchers). No
product source, CMake, tests, remote settings, tags or release URLs were touched.

## 0. How to read this

Three buckets, from the plan's rename matrix
(`.agents/docs/ProtoVirtuo-work-plan-2026-12-03/MIGRATION_AND_RELEASE.md` §1):

| Bucket | Meaning | Action now |
| --- | --- | --- |
| **(a) Display brand** | User-visible text that names the product | Changed locally in this slice |
| **(b) Compatibility identifiers** | Strings other software, old files or old installs depend on | Frozen; documented below |
| **(c) Remote migration** | Repository, Pages, release, binary and app-identity names | **Not changed**; needs separate authorization (T19) |

The plan explicitly says *"禁止用『旧名称全仓零匹配』作为验收"* — a zero-match
rename is the wrong acceptance criterion. Upstream attribution, legacy formats,
old environment variables and migration tests are expected to keep the old name.

## 1. Searches used as evidence

Run inside the worktree at `fc28e1d` on 2026-12-06:

```sh
grep -rliI "designelectronics" --exclude-dir=.git --exclude-dir=external --exclude-dir=build .
grep -rnoI "\b\(DE\|PV\)_[A-Z0-9_]*" --include='*.cpp' --include='*.h' --include='*.c' \
  --include='*.py' --include='*.js' src tools tests docs platform | ...
grep -n "SDL_GetPrefPath\|GetPrefPath" src -r
grep -n "kProjectFormat\|kLegacyProjectFormat\|kComponentFormat\|kTemplateFormat" src
```

Findings: `git grep -li designelectronics` reports 156 tracked files at this
commit. Most are legitimate: source-side identity (bucket c), legacy format
handling (bucket b), upstream attribution (allowlist), and URLs/artifacts
(bucket c). The display-only subset changed here is listed in §2.

## 2. Bucket (a) — display brand changed locally in this slice

The T15 display-only slice described below was text-only. The later 1.0 source rename (see §4.1) changed build and code identity as well.
Line numbers are for the post-edit files at this commit.

| File | String changed | Why |
| --- | --- | --- |
| `platform/linux/designelectronics.desktop` | `Name=designElectronics` → `Name=ProtoVirtuo`; `Comment=Design breadboard circuits…` → `…with ProtoVirtuo` | Desktop menu / app-grid label is display-only. `Exec`, `Icon`, `MimeType` and the file name are unchanged so the installed entry still starts the same binary and keeps file associations. |
| `platform/linux/designelectronics-mime.xml` | `<comment>designElectronics project|part</comment>` → `ProtoVirtuo project|part` | The `<comment>` is what file managers show. The `mime-type` ids `application/x-designelectronics*` and the `*.dez`/`*.dezpart` globs are untouched. |
| `platform/apple/Info.plist.in` | `CFBundleDisplayName` `designElectronics` → `ProtoVirtuo`; `CFBundleTypeName` and `UTTypeDescription` `designElectronics Project|Part` → `ProtoVirtuo Project|Part` | Display strings shown in Finder / Files app. `CFBundleIdentifier`, `CFBundleExecutable`, `CFBundleName` (from CMake) and the `org.designelectronics.*` UTI identifiers are untouched. |
| `platform/android/AndroidManifest-snippet.xml` | Header comment only | The snippet contains no `android:label`; the label and `applicationId` live in the SDL Gradle project and are app identity, not this file. A note now says so. |
| `README.md` (zh, main) | H1, hero `alt` text, new "品牌与兼容状态" section, compatibility note | Product name in the main README. All repository/release/Pages URLs and binary paths stay. |
| `README.en.md` | H1, hero `alt`, prose ("…can open it", "any copy of …", "…'s tools"), new "Brand and compatibility status" section | Same. |
| `README.zh-CN.md` | H1 "designElectronics 中文入口" → "ProtoVirtuo 中文入口" plus a note | Compatibility entry page. Links unchanged. |
| `docs/BUILDING.md` | H1, release-tag example message, iOS "Files app under *designElectronics*", "launches designElectronics", new "Compatibility and migration status" section | Docs describe the product; binary/bundle paths and application ids stay as-is on purpose. |
| `docs/PAGES.md` | New "品牌与迁移状态" note | Pages guide keeps every repository, domain and basePath string; only the product name is stated as ProtoVirtuo. |
| `docs/en/index.html` | `<title>`, `og:site_name`, `og:title`, `og:image:alt`, `twitter:title`, nav brand, app heading/iframe title, prose brand mentions, footer brand, `document.title` JS (19 string edits total) | Documentation site display text. All `LeonhardtHUST.github.io/designElectronics/…` URLs, download filenames, `designElectronics.app|.exe|.js|.wasm|.data`, the `format: designElectronics` example and the MCP config key are unchanged. |
| `docs/zh/index.html` | `<title>`, nav brand | Same rule: display text only; canonical/hreflang/release/Pages URLs untouched. |
| `docs/BRAND_RENAME.md` | New file (this one) | The inventory deliverable itself. |

Attribution text that happened to contain the old name was deliberately kept in
place — see §5. In particular `docs/en/index.html` still says *"the original
designElectronics project by rORrEtboLt"*, and the Product Hunt card still says
"The upstream project on Product Hunt".

## 3. Bucket (b) — identifiers that must stay for compatibility

These are frozen in this slice. Changing any of them silently breaks old files,
old clients, old installs or tests. The owner of each file (source/CMake) must
make a separate, tested change if the rename is ever carried into code.

### 3.1 Legacy `.dez` / `.dezpart` format markers

| String | Location | Why it stays |
| --- | --- | --- |
| `"format": "designElectronics"` | `src/resources/resource_types.h:18` (`kLegacyProjectFormat`, max legacy version 4 at line 20); reader `src/doc.cpp:1119-1121` | Files written by older builds (v1 through the 0.9.0 v4 files) carry this marker. Renaming it would make existing `.dez` files unreadable. |
| `"app": "designElectronics <version>"` | `src/doc.cpp:850` (legacy v3 encode), `src/doc.cpp:1653,1660` (`0.8.7` replay fixtures), `src/doc.cpp:1555` (`"designElectronics 0.9.0"` semantics switch) | The `app` string is diagnostic metadata *and* a semantic switch for 0.9.0 files. |
| `"format": "designElectronics-part"` | accepted on import: `src/app.cpp:588`; written for datasheet-block MCP input: `src/mcp.cpp:745` | Old `.dezpart` files and existing MCP clients use it. Current v3 resources write `ProtoVirtuo-part` (`src/resources/resource_types.h:23`, `src/doc.cpp:809`) — both are accepted. |
| `"format": "designElectronics"` in examples/fixtures | `examples/*.dez`, `tests/**/*.dez` (e.g. `tests/baseline/projects/*.dez`, `tests/fixtures/acceptance/netlist/legacy-*.dez`) | Frozen test fixtures; they must keep the legacy marker. |
| `"format": "designElectronics"` in docs example | `docs/en/index.html` line with `"format": "designElectronics", "version": 1` | A legitimate v1 example. **Do not** rewrite it to ProtoVirtuo; v1 is not v4. `docs/FILE_FORMAT.md` (outside this lease) is stale relative to `kProjectFormat = "ProtoVirtuo"` and needs the owner's format update. |

New documents already write `"format": "ProtoVirtuo"` and version 4
(`src/resources/resource_types.h:16-18`; `src/doc.cpp:848-850`). That part of the
rename is code-owned and already landed before this slice; the reader keeps the
legacy path.

### 3.2 MCP tool names and protocol fields

| String | Location | Why it stays |
| --- | --- | --- |
| 23 frozen legacy tool names: `list_parts`, `get_part_info`, `add_part`, `move_part`, `remove_part`, `connect`, `remove_wire`, `place_on_breadboard`, `simulate`, `autoroute`, `run_drc`, `export`, `get_design`, `new_design`, `open_design`, `save_design`, `load_example`, `set_part_properties`, `list_part_models`, `get_part_model`, `import_part_model`, `export_part_model`, `delete_part_model` | handlers in `src/mcp.cpp`; spec table `src/mcp/mcp_schemas.h` ("the frozen 23 names") | Existing MCP clients, prompts and tests call these exact names. T14B added `catalog_bundle_analyze|build|export|install|uninstall_plan`, `assembly_bundle_capture|insert`, `library_list|get|export|validate|plan_import|commit_import|remove`, `get_library_settings`, `set_library_settings`, `undo_transaction`, `redo_transaction`, `analyze_placement` — additive only, never renames. |
| `protocolVersion: "2025-06-18"` | `src/mcp.cpp:55` (`kProtocolVersion`) | The only revision the server advertises. Negotiation is frozen by T03. |
| JSON-RPC fields `jsonrpc`, `id`, `method`, `params`, `result`, `error`, `initialize`, `tools/list`, `tools/call`, `notifications/…` | `src/mcp.cpp` envelope | Standard MCP wire format. |
| `serverInfo.name: "designElectronics"` | `src/mcp.cpp:1314` | **Still old.** This is a client-visible identity string. Changing it is a code change with a compatibility window (clients key caches/logs by it); T15 requests the owner coordinate it with the MCP doc and `docs/MCP.md`. It is *not* renamed from here. |
| `hello` response field `app == "designElectronics"` | `src/live.cpp:233` | Bridge identity check. If the app renamed one side without the other, `--mcp` would refuse to attach. Must change atomically in app + client. |
| live-bridge record fields: `protocol`, `pid`, `port`, `token`, `version`, `exe`, `startedAt`, `focusAt`, `target{instance_id, document_uid, epoch, revision}` | `src/live.cpp:66-88`; `src/live.h:13` (`kBridgeProtocol = 1`) | On-disk record written under the preferences dir; bumping `protocol` or renaming fields breaks old clients. |
| `PV_DOCUMENT_OPERATIONS_DIR`, `DE_LIVE_DIR` | `src/mcp.cpp:227`, `src/agent.cpp:260`, `src/live.cpp:124` | Test/portable overrides that already exist in CI scripts. |

### 3.3 Environment variables

Both prefixes are already in use by scripts and CI; the plan freezes the old
`DE_*` names as compatible aliases (MIGRATION_AND_RELEASE §1). Do not rename.

| Variable | Evidence | Purpose |
| --- | --- | --- |
| `DE_LIVE_DIR` | `src/live.cpp:124`, `src/live.h:47`, `src/storage/app_paths.cpp:76` | Live bridge record directory override. |
| `DE_PARTS_DIR` | `src/partmodels.cpp:65`, `src/storage/app_paths.cpp:76` | Legacy user-parts directory input. |
| `DE_HISTORY_DIR` | `src/history.cpp:58`, `src/storage/app_paths.cpp:76` | Version-history directory override. |
| `DE_NO_USER_PARTS` | `src/partmodels.cpp:352`, `src/partmodels.h:67` | Skip the user part library. |
| `DE_NO_LIVE` | `src/main.cpp:1791`, `src/agent.cpp:299`, `tools/gui_smoke_headless.py`, `tests/harness/mcp_stdio_client.py` | Disable bridge publishing for throwaway test windows. |
| `DE_NGSPICE_LIB` | `src/ngspice_backend.cpp:93`, `src/main.cpp:1782` | Explicit libngspice path. |
| `DE_GITHUB_API` | `src/history.cpp:228`, `tests/github_mock_test.py` | Mock GitHub API base for tests. |
| `DE_NGSPICE_DESKTOP` / `DE_VENDOR_SDL` | `src/ngspice_backend.h`, `CMakeLists.txt:10` | Compile-time switches (macro / CMake option). |
| `PV_DATA_DIR` | `src/storage/app_paths.cpp:76`, `src/ui/resource_manager.h:515`, `src/partmodels.cpp:70-72` | Unified resource Root override. **Already `PV_`**; stays. |
| `PV_NATIVE_STORAGE` | compile flag in `src/commands/`, `src/mcp/` | Build switch. |
| `PV_DOCUMENT_OPERATIONS_DIR` | `src/agent.cpp:260`, `src/mcp.cpp:227` | Operation receipt/log directory. |
| `PV_TEST_BINARY` | `tests/harness/*.py`, `tests/harness/README.md` | Harness binary path; CI passes the real exe explicitly. |

No new `PV_*` aliases were introduced in this slice; adding them is a code
change owned by the source owner, and the precedence rule must be documented
(`PV_DATA_DIR` wins over `DE_PARTS_DIR` etc. — see `AppEnvironment::capture`).

### 3.4 Data directories and files

| Item | Evidence | Why it stays |
| --- | --- | --- |
| `SDL_GetPrefPath("designElectronics", "designElectronics")` | `src/app.cpp:37,172,662`, `src/settings.cpp:16`, `src/live.cpp:126`, `src/history.cpp:29` | Per-OS user data root. Renaming it loses `config.toml`, history, autosave and the live records of every existing install. A migration (copy + marker) is required first — plan §2 — and is out of scope here. |
| `config.toml`, `config.toml.bak`, `settings.json`, `settings.json.bak` | `src/settings.cpp:32-35` | Preferences file names; `settings.json` is the legacy migration input. |
| `autosave.dez` | `src/storage/app_paths.cpp:92` | Crash-recovery file. |
| `history/`, `parts/`, `templates/`, `bundles/`, `data/` | `src/storage/app_paths.cpp:65-68,91-94` | Data-root layout. |
| `agent/instances/<pid>.json`, `agent/mcp.json` | `src/live.cpp:130,144`, `src/agent.cpp:634` | Bridge records and generated MCP config. Transient, but the directory name is part of the live-bridge discovery contract. |
| `data-root.v1.json`, `.pv-data-root.lock` | `src/storage/app_paths.cpp:13-14` | Data-root migration state and cross-process lock. |

### 3.5 Platform / app-identity identifiers

| Identifier | Evidence | Why it stays |
| --- | --- | --- |
| `project(designElectronics …)` / target `designElectronics` | `CMakeLists.txt:2,233,234` | Build target and binary name; renaming is a CMake/source change owned by the integrator (acceptance: "CMake/核心源码改名由owner集成"). |
| `MACOSX_BUNDLE_GUI_IDENTIFIER org.designelectronics.app` | `CMakeLists.txt:417`; app metadata `src/app.cpp:26` | Bundle/application id. Changing it changes macOS/iOS sandbox and preferences identity. |
| `org.designelectronics.project`, `org.designelectronics.part` | `platform/apple/Info.plist.in` (`UTTypeIdentifier`, `LSItemContentTypes`) | Exported UTI identifiers; changing them can orphan file associations. |
| `application/x-designelectronics`, `application/x-designelectronics-part` | `platform/linux/designelectronics-mime.xml` | MIME type ids used by desktop file associations and `MimeType=` in the `.desktop` file. |
| Gradle `applicationId "org.designelectronics.app"`, shared library `main` | `docs/BUILDING.md` §Android | Android package identity and SDL entry contract. |
| `.dez` / `.dezpart` extensions | `src/doc.h:16`, `platform/*` | File format identity; old files must keep opening. |
| Web artifacts `designElectronics.js/.wasm/.data` | `CMakeLists.txt:422`, `.gitignore` (web build output), `.github/workflows/pages.yml` | Pages loader and CI copy step; renaming requires the coordinated T16 loader change. |
| Download assets `designElectronics-macOS.zip`, `-Windows-x64.zip`, `-Linux-x86_64.tar.gz` | `.github/workflows/build.yml` matrix, readmes | Release asset URLs are quoted in readmes and external links. |
| Linux icon name `designelectronics` | `.desktop` `Icon=`, `CMakeLists.txt:441-442` (`RENAME designelectronics.png/.svg`) | Installed icon file names referenced by the `.desktop` file. |

### 4.1 ProtoVirtuo 1.0 source rename (executed 2026-12-07)

Authorized by the owner and implemented on `main`: the CMake project/target, Linux binary,
macOS bundle/executable and Windows executable are `ProtoVirtuo`; the preference/data root is
`ProtoVirtuo` with a bounded first-start copy from the legacy `designElectronics` root (the old
tree is never deleted or overwritten); the MCP `serverInfo.name` is `ProtoVirtuo`; the live bridge
keeps protocol 1 and accepts the legacy `designElectronics` client identity; Web artifacts are
`ProtoVirtuo.js/.wasm/.data` and the loader mounts the new root. Native projects default to
`.pvt`; `.dez` is still read and saved, and the legacy `format: designElectronics` /
`designElectronics-part` markers and builtin ids stay readable.

Deliberately kept: `org.designelectronics.app` (update/preference continuity), MIME/UTI ids and
`application/x-designelectronics*`, the `DE_*`/`PV_*` environment variables, the legacy bridge
identity, and the `designElectronics-*` release asset filenames so existing download links and
checksums stay valid. Upstream attribution (`rORrEtboLt/designElectronics`, Nesara Hippla, MIT)
is untouched.

## 4. Bucket (c) — remote migration (executed 2026-12-06 under explicit owner authorization)

The owner authorized the remote migration. Executed: repository rename to
`LeonhardtHUST/ProtoVirtuo`, link/Pages URL migration, branch push, `v0.9.0`
tag/release and the Pages deployment. Kept for compatibility: `.dez`/format
markers, MCP tool names/protocol, `DE_*`/`PV_*` env vars, data roots, MIME/UTI
ids and the `designElectronics-*` release asset filenames. The table below is
the pre-migration inventory retained as the migration record.

| Item | Current value | Migration note |
| --- | --- | --- |
| GitHub repository name | `LeonhardtHUST/designElectronics` | Rename plus redirects; plan says the final maintenance step. Cannot be done from a worktree. |
| Repository/Pages URLs | `https://LeonhardtHUST.github.io/designElectronics/`, `/en/`, `/zh/`, `/app/`, `/embed/` | GitHub Pages URLs do **not** auto-redirect on repository rename. Need a custom domain, or an old-site redirect that preserves query/fragment (share links carry the design in the fragment). |
| Project basePath | `/designElectronics/` | Tied to the Pages URL; loader uses relative paths (`docs/app/loader.js`, `docs/embed`) — renaming the project path requires loader/CI coordination (T16). |
| Release asset filenames/URLs | `designElectronics-macOS.zip`, `designElectronics-Windows-x64.zip`, `designElectronics-Linux-x86_64.tar.gz` | Historical release URLs would 404 after rename; keep the filenames or publish redirect notes. |
| Web build artifacts + loader | `designElectronics.js/.wasm/.data`, `docs/app/`, `docs/embed/`, `.gitignore`, `pages.yml` build loop | Coordinated source+CI+loader rename (T16). |
| Executable / bundle / app display in code | `build/ProtoVirtuo`, `build/ProtoVirtuo.app`, `designElectronics.exe`, window title `src/app.cpp:81`, About `src/app.cpp:917`, `SDL_SetAppMetadata` `src/app.cpp:26` | CMake/source rename; owner integrates. This slice only changed the *launcher display* strings. |
| New app id `io.github.leonhardthust.protovirtuo` (proposed) | not implemented | Plan says T01 freezes the id and the platform owner validates install/file association. Do not rename bundle ids ad hoc. |
| MCP `serverInfo.name`, bridge `app` identity, generated `mcp.json` server key | `designElectronics` (`src/mcp.cpp:1314`, `src/live.cpp:233`, `src/agent.cpp:634`) | Atomic app+client change; see §3.2. |
| i18n display strings (`i18n/en.json`, `i18n/zh-CN.json`, 11 keys per language) | e.g. `menu.help.about`, `filter.project`, `about.fork` | Source-owned; `tools/i18n_check.py --strict` must stay green. Not in this lease. |
| Gerber comment / release notes / CLA / upstream docs | `src/export.cpp:174`, `.github/release-notes.md`, `CLA.md`, `docs/MCP.md`, `docs/FILE_FORMAT.md`, `docs/index.html` | Out of lease or identity/attribution; owner follow-ups. `docs/index.html` (root Chinese homepage) is deliberately untouched here (see §7). |
| `git remote`, tags, `gh release`, Pages settings | — | Forbidden in this slice; require separate authorization. |

## 5. Preserved upstream attribution / licence allowlist

These must never be renamed, removed or "normalised" by the brand migration.
`src/main.cpp:1594-1595` even self-tests that the two upstream URLs are present
in the embedded `CREDITS.md`.

| Item | Exact evidence | Rule |
| --- | --- | --- |
| Original author and copyright | `LICENSE`: `Copyright (c) 2026 Nesara Hippla`; `THIRD_PARTY_NOTICES.md:16-18` | Keep verbatim; the fork does not replace the original copyright. |
| MIT licence | `LICENSE` (project code), `THIRD_PARTY_NOTICES.md` §Project | Keep; do not relicense. |
| Upstream repository | `CREDITS.md`: `rORrEtboLt/designElectronics`; `README*.md`; `docs/*/index.html` note | Keep the upstream name and URL as attribution, not as the local brand. |
| Fork repository identity | `CREDITS.md`, `README*.md`: `LeonhardtHUST/designElectronics` | Stays until the authorized remote rename; docs must not claim the new repo exists. |
| Contribution terms | `CLA.md` ("Thank you for contributing to designElectronics"), `.github/workflows/cla.yml` (`path-to-document` upstream URL, allowlist) | Legal text and bot config; out of scope and must not be rewritten casually. |
| Product Hunt campaign | `docs/en/index.html` badge: `producthunt.com/products/designelectronics`, `badge-designelectronics`, `alt="designElectronics logo"` | External historical campaign asset; keep (URL slug is not ours to rename). |
| Third-party components | `THIRD_PARTY_NOTICES.md`: SDL3 (zlib), SDL3_ttf (zlib), libwebp (BSD-3), stb (MIT selected), NanoSVG (zlib + AGG/canvg notices), minih264/minimp4 (CC0) | Keep every author, licence and derivation-chain notice. |
| Fonts | `CREDITS.md` §字体与衍生链; `assets/fonts/OFL-SarasaGothic.txt`, `OFL-JetBrainsMapleMono.txt` | Sarasa Gothic SC © Renzhi Li (Belleve Invis) and JetBrains Maple Mono © Space Time, both SIL OFL 1.1, with their reserved-font-name / derivation notices. Fonts are not MIT. |
| Distribution requirement | `CREDITS.md` §维护约定; CI copies `CREDITS.md`, `THIRD_PARTY_NOTICES.md`, `LICENSE` into desktop packages and the Pages site | The rename must keep shipping all three files and keep the offline About/licenses viewer working. |

Verification that attribution is intact after this slice:

```sh
git diff --stat -- LICENSE CREDITS.md THIRD_PARTY_NOTICES.md CLA.md   # empty
grep -n "Nesara Hippla" LICENSE CREDITS.md THIRD_PARTY_NOTICES.md
```

## 6. Compatibility and migration status

Canonical status; `docs/BUILDING.md` carries a short summary that points here.

- **Done now (display only):** `.desktop` name/comment, MIME comments,
  `Info.plist.in` display/type/UTDescription strings, Android snippet comment,
  README and docs-site brand text. Zero build-step changes.
- **Frozen now (must keep):** section §3 — format markers, MCP tool names and
  protocol fields, `DE_*`/`PV_*` env vars, data root and file names, bridge
  identity, bundle/app/MIME/UTI ids, `.dez`/`.dezpart`, artifact filenames.
- **Pending (authorized remote work):** section §4 — repository rename, Pages
  URL/basePath migration, release asset rename, web artifact rename, binary and
  app-id rename, MCP/`serverInfo` sync.
- **Legacy behaviour:** v≤3 projects write `"format": "designElectronics"`;
  v4 writes `"format": "ProtoVirtuo"`; readers accept both, and old readers
  reject v4 instead of silently misreading scoped nets. The version switch is
  already in `src/doc.cpp` and was not modified here.
- **CI:** `.github/workflows/*.yml` are unchanged; the Linux Xvfb headless gate,
  self-test, MCP harness and translation checks keep running exactly as on
  `fc28e1d`. Reasons in §7.

## 7. Deliberately left unchanged in this slice

| Item | Why |
| --- | --- |
| `.github/workflows/build.yml`, `pages.yml`, `cla.yml`, `dependabot.yml` | No display-name change requires a build-step change: packaging copies the edited `platform/` files as-is, and `Info.plist.in` is consumed at build-config time. Artifact names, release asset URLs, the WASM filename loop and the CLA document URL are compatibility surfaces (§3, §4), so changing them here would break CI/release links without authorization. Re-validated anyway (§8). |
| `docs/index.html` (root Chinese homepage) | Outside this task's lease (`platform/**`, `README*.md`, `docs/BUILDING.md`, `docs/PAGES.md`, `docs/en/**`, `docs/zh/**`, `.github/workflows/**`). It still shows the old brand and should receive the same display-only edits by its owner. |
| `docs/app/`, `docs/embed/`, `docs/app/loader.js` | Owned by T16 and blocked on the artifact rename. |
| `docs/FILE_FORMAT.md`, `docs/MCP.md`, `docs/DEPENDENCIES.md`, `docs/PART_MODELS.md`, … | Outside the lease; the format doc is already partly stale (`format` marker) and needs the owner's format update, not a drive-by brand edit. |
| `src/**`, `CMakeLists.txt` | Forbidden by the task; app/bundle/MCP/data-dir rename is owner-integrated after tests. |
| `i18n/*.json` | Source-owned display strings; `tools/i18n_check.py --strict` gate. |
| `docs/app/index.html`, `docs/embed/index.html` | Not in lease; also tied to the WASM artifact name. |
| Any `git remote`, tag, release, Pages API call | Not authorized; T19 scope. |

## 8. Validation performed

Executed from the worktree root after the edits (all commands exit 0):

```sh
$ git diff --check
# exit 0, no whitespace errors

$ python3 -c "import yaml,glob; [yaml.safe_load(open(f)) for f in glob.glob('.github/workflows/*.yml')]"
# parsed ok: build.yml, cla.yml, pages.yml, dependabot.yml

$ python3 - <<'PY'
import xml.etree.ElementTree as ET
ET.parse('platform/linux/designelectronics-mime.xml')   # well-formed
ET.parse('platform/apple/Info.plist.in')                # well-formed
txt = open('platform/android/AndroidManifest-snippet.xml').read()
ET.fromstring('<manifest xmlns:android="http://schemas.android.com/apk/res/android">'
              + txt + '</manifest>')                    # fragment well-formed in manifest context
PY
# exit 0

# Structural proof that each edit stayed inside text nodes / attribute values:
# the element-tag name sequence is identical before vs after.
#   docs/en/index.html             1885 tokens identical
#   docs/zh/index.html              177 tokens identical
#   platform/apple/Info.plist.in    186 tokens identical
#   platform/linux/...-mime.xml      14 tokens identical
#   platform/android/...snippet.xml   18 tokens identical
# exit 0

$ python3  # desktop entry assertions
# PASS Type=Application
# PASS Name=ProtoVirtuo
# PASS Exec still designElectronics
# PASS Icon unchanged
# PASS MimeType unchanged
```

Environment limits: `xmllint`, `plutil`, `shellcheck`, `yamllint` and
`desktop-file-validate` are **not installed** here, so XML was validated with
`xml.etree.ElementTree`, YAML with PyYAML 6.0.1, and the `.desktop` file with
Python `configparser` plus explicit key assertions. The Android snippet is a
fragment (it is merged into a manifest), so it was validated wrapped in a
`<manifest>` root that declares the `android:` namespace.

No workflow, CMake, source or test file was modified; `git status --porcelain`
lists only leased files plus this document.

## 9. Owner handoff requests (code-side, not part of this slice)

1. **CMake/source owner:** rename target/bundle/app id, data root (with migration
   first, plan §2), web artifacts and Gerber comment; keep the legacy reader.
2. **MCP owner:** change `serverInfo.name` and the bridge `hello.app` identity in
   one commit with `docs/MCP.md`; keep the 23 frozen tool names and
   `protocolVersion 2025-06-18`.
3. **i18n owner:** update the 11 display keys per language; run
   `python3 tools/i18n_check.py --strict`.
4. **Docs owner:** apply the same display edits to `docs/index.html`,
   `docs/FILE_FORMAT.md`, `docs/MCP.md`.
5. **T19:** repository rename, Pages/redirect plan for share links (fragments!),
   release asset naming, and a verification pass that old links and old `.dez`
   files still work.
