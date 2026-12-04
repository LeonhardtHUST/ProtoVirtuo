# T04 resource tests and integration

The transactional resource entry points are opt-in; the classic app is still
linked and tested with its existing entry points. No index generation, file
installation, GUI activation, or request receipt is published by T04.

## Register with the lead-owned build

- Add `src/resources/resource_validation.cpp`, `resource_registry.cpp`, and
  `resource_service.cpp` to the product sources.
- Add an isolated `pv_resource_test` target from `resources.cpp`, `src/json.cpp`,
  and those three resource sources (`src` include; thread linkage where needed).
  Call it with the absolute `docs/contracts/examples` path and a fresh, writable
  scratch directory; apply a CTest `TIMEOUT` of 30 seconds. Alternatively run as
  below. `classic_adapter.cpp` is a second test exercising the actual PartDef
  and embedded part-table adapter; link the app's model objects and embedded
  parts/i18n data (or use the GNU/WSL test link below).

## T05 / T07 handoff

- Bootstrap `ResourceRegistry::scan(entries, persistedSelections, issues)` from
  **validated** builtin and stored snapshots; use the same `validateResource`
  options when hydrating snapshots and previewing sources. Absent and explicit
  null active selections are distinct. Document-only origins are exact-resolve
  candidates, not palette authority. Normalized legacy projections from trusted
  storage require `allowResolvedLegacy`; leave it off for author input.
- `ResourceService::preview` examines one captured library generation. Read the
  resulting `ImportPlan` as metadata; admit fresh commits using `pin(plan.id)`.
  Do not repin after queue wait: hold that `PinnedBatch` until completion or
  cancellation. Once unable to pin, fresh admission gets `PLAN_EXPIRED`.
- Under the T05 commit lock, first perform durable locator/digest replay, then
  root/revision CAS and `recheckPreparedBatch`. Publish `batch.changes` plus the
  applicable ownership and receipt in the same durable generation. Use exact
  snapshots' canonical bytes, not a new JSON pass over the request. The last
  plan choice (when a root was planned) is the root decision; if it keeps a
  **different** installed root, do not publish ownership for the discarded
  incoming closure. `batch.descriptors` and the plan's digest/closure describe
  the incoming validated descriptor after copy-as-new, not that existing root.
- T07 supplies `normalizeTemplate(Json&, ResourceIssues&, pointer)` before
  template preview can succeed. It receives the strict descriptor with
  `variant.id` already materialized and common PartDef shape/bus checks done;
  it owns raw template-only rules, position transformation, and normalized
  geometry viability. Test the template hash vector through the **production**
  callback; T04 tests only the exact-vector/normalizer boundary. T04 does not
  implement a second grid or contact engine.
- T06/T09/T12 should supply their respective document/electrical/assembly
  semantic validators. T04 validates assembly closure and shared resource
  shape, not the complete wire attachment/net-scope topology. Do not advertise
  complete assembly import until that validator is wired. `classicPartResourceOptions`
  supplies legacy dispatch callbacks. `partModelFromSnapshot` consumes frozen
  data without touching the classic registry; `legacyPartDescriptor` exports
  proven legacy snapshots or rejects a native downgrade, it does not infer a
  simulator model from type/name.

## Native standalone commands (WSL2 / GCC)

From the dedicated worktree, with `BUILD` the private CMake build directory and
`SDL_PREFIX` the existing SDL prefix:

```sh
scratch=$(mktemp -d "$BUILD/resources-test.XXXXXXXX")
timeout 120 c++ -std=c++17 -O1 -Wall -Wextra -Werror -pthread -Isrc \
  tests/resources/resources.cpp src/json.cpp \
  src/resources/resource_{validation,registry,service}.cpp -o "$scratch/test"
timeout 30 "$scratch/test" docs/contracts/examples "$scratch"
# Repeat with -DPV_JSON_PORTABLE_FLOAT_CONVERSION and a new scratch directory
# to exercise the non-charconv path used by some libc++ toolchains.

timeout 120 c++ -std=c++17 -O1 -ffunction-sections -fdata-sections \
  -Wl,--gc-sections -pthread -Isrc -I"$SDL_PREFIX/include" \
  tests/resources/classic_adapter.cpp \
  src/{partmodels,partlib,partdata,catalog,packages,i18n,colorcode,toml,json}.cpp \
  src/resources/resource_validation.cpp \
  "$BUILD/CMakeFiles/designElectronics.dir/partdata_blob.c.o" \
  "$BUILD/CMakeFiles/designElectronics.dir/i18n_blob.c.o" -o "$scratch/adapter"
timeout 30 "$scratch/adapter"
```
