// Web durable library adapter — translation-unit slot.
//
// The implementation lives in `web_storage.h` as `inline` code and is compiled
// through `src/web.cpp`:
//
//     #include "storage/web_storage.cpp"   // see src/web.cpp
//
// Reason: the Web target compiles an explicit source list from CMakeLists.txt,
// and CMakeLists.txt is outside T16's write lease. A header-only adapter gives
// the Web build the durable store with **no build-system change at all**, and
// keeps a single definition of every symbol (`inline` functions are deduplicated
// per linker), so adding this file to `DE_SOURCES` later is a no-op: it can be
// done by the integrator without touching `src/web.cpp`.
//
// This file is therefore deliberately a thin slot: it exists so the pair
// web_storage.{h,cpp} is a normal part of the storage layer, it includes the
// header for standalone compile checks, and it records the build-system handoff
// in one place:
//
//   HANDOFF (build system, not required for this change):
//     add `src/storage/web_storage.cpp` to DE_SOURCES guarded by
//     `if(EMSCRIPTEN)`, then drop the `#include "storage/web_storage.cpp"`
//     from src/web.cpp. No other change is needed: no new dependencies, no
//     new link flags, and behaviour is identical (inline symbols deduplicate).
//
// What the adapter does NOT need, and why it is not `pv::LibraryStore`:
//   * `pv::LibraryStore` requires flock/O_EXCL/fsync/fs::rename and refuses to
//     run on Emscripten (src/storage/library_store.cpp throws
//     "Native durable storage is unavailable on this platform").
//   * The Web build has no PV_NATIVE_STORAGE and no cross-process lock; the
//     browser provides IndexedDB and the page owns FS. The adapter keeps the
//     durability *contract* (explicit mount state, storage generation, async
//     receipts, typed failures) without the native-only mechanisms.

#include "storage/web_storage.h"

// While the header carries the implementation it must stay header-only: a
// non-inline function here would be a second definition once src/web.cpp also
// includes this slot.
static_assert(sizeof(pv::web::CacheState) > 0, "web_storage.h must remain included and inline-only");
