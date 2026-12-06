// Hermetic unit test for the loader's durable-library state machine (T16).
//
// docs/app/loader.js owns the platform half of the Web durable store: opening
// IndexedDB, populating the virtual FS before main(), snapshotting the FS and
// committing one IndexedDB transaction. This test runs that code in a Node `vm`
// with a fake FS, a fake IndexedDB and a fake Emscripten Module, so the state
// machine can be exercised without a browser:
//
//   * mount populates the FS *before* callMain() runs (the ordering the app's
//     startup depends on) and reports the persisted generation;
//   * a refused/no-IndexedDB context is typed PERSISTENCE_DENIED;
//   * a corrupt snapshot is refused instead of materialised;
//   * a flush commits atomically; an aborted (quota) transaction publishes
//     nothing and reports QUOTA_EXCEEDED;
//   * a "reload" (a second loader instance on the same database) restores the
//     files that a flush committed;
//   * a completion that never arrives stays pending (the WASM side reports it
//     as `unknown`, never as saved).
//
// Usage: node tests/web_library/unit/loader_store_unit.mjs
import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import vm from 'node:vm';
import { fileURLToPath } from 'node:url';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, '../../..');
const LOADER = path.join(REPO, 'docs/app/loader.js');
const SOURCE = fs.readFileSync(LOADER, 'utf8');

const results = [];
function test(name, fn) {
  try {
    fn();
    results.push({ name, ok: true });
    console.log(`PASS ${name}`);
  } catch (error) {
    results.push({ name, ok: false, detail: error && error.message });
    console.log(`FAIL ${name} — ${error && error.message}`);
  }
}

const tick = (ms = 0) => new Promise((resolve) => setTimeout(resolve, ms));

// ---------------------------------------------------------------------------
// Fake virtual filesystem (the part of Emscripten's FS the loader uses)
// ---------------------------------------------------------------------------
function createFakeFS(initialRoot = '/libsdl/designElectronics/designElectronics') {
  const dirs = new Set(['/']);
  const files = new Map(); // path -> { data: Uint8Array, mtime: number }
  const median = (p) => {
    const at = p.lastIndexOf('/');
    return at <= 0 ? '/' : p.slice(0, at);
  };
  const fs_ = {
    root: initialRoot,
    mkdirTree(p) {
      let cur = '';
      for (const part of p.split('/').filter(Boolean)) {
        cur += '/' + part;
        dirs.add(cur);
      }
      return cur;
    },
    writeFile(p, data) {
      fs_.mkdirTree(median(p));
      // ArrayBuffer.isView is realm-independent: the loader runs inside the vm
      // context and hands us its own Uint8Array instances.
      const bytes =
        data && ArrayBuffer.isView(data)
          ? new Uint8Array(data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength))
          : new TextEncoder().encode(String(data));
      files.set(p, { data: bytes, mtime: Date.now() });
    },
    readFile(p) {
      const entry = files.get(p);
      if (!entry) throw new Error(`ENOENT ${p}`);
      return entry.data;
    },
    readdir(p) {
      if (!dirs.has(p) && p !== '/') throw new Error(`ENOTDIR ${p}`);
      const names = [];
      for (const dir of dirs) {
        if (dir === p) continue;
        if (median(dir) === p) names.push(dir.slice(dir.lastIndexOf('/') + 1));
      }
      for (const file of files.keys()) {
        if (median(file) === p) names.push(file.slice(file.lastIndexOf('/') + 1));
      }
      return ['.', '..', ...names];
    },
    stat(p) {
      if (dirs.has(p)) return { mode: 0o040000, mtime: Date.now(), size: 0 };
      const entry = files.get(p);
      if (!entry) throw new Error(`ENOENT ${p}`);
      return { mode: 0o100000, mtime: entry.mtime, size: entry.data.length };
    },
    isDir(mode) {
      return (mode & 0o170000) === 0o040000;
    },
    isFile(mode) {
      return (mode & 0o170000) === 0o100000;
    },
    // helpers for assertions
    listAll() {
      return Array.from(files.keys()).map((p) => p.replace(initialRoot + '/', '')).sort();
    },
    readText(relative) {
      const entry = files.get(initialRoot + '/' + relative);
      return entry ? new TextDecoder().decode(entry.data) : null;
    },
  };
  fs_.mkdirTree(initialRoot);
  return fs_;
}

// ---------------------------------------------------------------------------
// Fake IndexedDB: just the surface the loader uses, with real transaction
// semantics (one commit, abort rolls everything back).
// ---------------------------------------------------------------------------
function createFakeIndexedDB(options = {}) {
  const databases = new Map();
  function makeDatabase(name) {
    if (!databases.has(name)) databases.set(name, new Map());
    const stores = databases.get(name);
    const db = {
      objectStoreNames: { contains: (storeName) => stores.has(storeName) },
      createObjectStore(storeName) {
        stores.set(storeName, new Map());
        return { name: storeName };
      },
      close() {},
      transaction(storeNames, mode) {
        const names = Array.isArray(storeNames) ? storeNames : [storeNames];
        for (const storeName of names) if (!stores.has(storeName)) stores.set(storeName, new Map());
        const snapshot = new Map(names.map((storeName) => [storeName, new Map(stores.get(storeName))]));
        const pending = [];
        const tx = {
          mode,
          error: null,
          oncomplete: null,
          onerror: null,
          onabort: null,
          aborted: false,
          objectStore(storeName) {
            const store = stores.get(storeName);
            if (!store) throw new Error(`NotFoundError: no store ${storeName}`);
            return {
              get(key) {
                const request = { result: undefined, onsuccess: null, onerror: null };
                pending.push(() => {
                  request.result = store.get(key);
                  if (request.onsuccess) request.onsuccess();
                });
                return request;
              },
              getAll() {
                const request = { result: [], onsuccess: null, onerror: null };
                pending.push(() => {
                  request.result = Array.from(store.values());
                  if (request.onsuccess) request.onsuccess();
                });
                return request;
              },
              getAllKeys() {
                const request = { result: [], onsuccess: null, onerror: null };
                pending.push(() => {
                  request.result = Array.from(store.keys());
                  if (request.onsuccess) request.onsuccess();
                });
                return request;
              },
              put(value, key) {
                pending.push(() => store.set(key, value));
                return { onsuccess: null, onerror: null };
              },
              clear() {
                pending.push(() => store.clear());
                return { onsuccess: null, onerror: null };
              },
            };
          },
          abort() {
            if (tx.aborted) return;
            tx.aborted = true;
            for (const [storeName, saved] of snapshot) stores.set(storeName, saved);
            setTimeout(() => {
              if (tx.onabort) tx.onabort();
            }, 0);
          },
        };
        setTimeout(() => {
          if (tx.aborted) return;
          for (const apply of pending) {
            if (tx.aborted) return;
            apply();
          }
          if (tx.oncomplete) tx.oncomplete();
        }, 0);
        return tx;
      },
    };
    return db;
  }
  return {
    databases,
    open(name) {
      if (options.throwOnOpen) throw new DOMException('storage blocked by policy', 'SecurityError');
      const request = { result: null, error: null, onsuccess: null, onerror: null, onupgradeneeded: null, onblocked: null };
      setTimeout(() => {
        const db = makeDatabase(name);
        request.result = db;
        if (request.onupgradeneeded) request.onupgradeneeded();
        if (request.onsuccess) request.onsuccess();
      }, 0);
      return request;
    },
    // independent read for assertions (like the browser-side test does)
    dump(name) {
      const stores = databases.get(name);
      if (!stores) return { files: {}, manifest: null };
      const files = {};
      for (const [key, value] of stores.get('files') || []) files[key] = value;
      const manifest = (stores.get('meta') || new Map()).get('manifest') || null;
      return { files, manifest };
    },
  };
}

function seedDatabase(idb, name, files, manifest = null) {
  const stores = idb.databases.get(name) || new Map();
  idb.databases.set(name, stores);
  const filesMap = new Map();
  for (const [key, value] of Object.entries(files)) filesMap.set(key, value);
  stores.set('files', filesMap);
  stores.set('meta', new Map(manifest ? [['manifest', manifest]] : []));
  return stores;
}

class FakeDomException extends Error {
  constructor(message, name) {
    super(message);
    this.name = name;
  }
}

// ---------------------------------------------------------------------------
// Runs loader.js in a vm sandbox and returns the handles the test needs.
// ---------------------------------------------------------------------------
async function loadLoader({ indexedDB, fs: fakeFs = createFakeFS(), mode = 'app' } = {}) {
  const events = [];
  const consoleCalls = [];
  const sandbox = {
    console: {
      log: (...args) => consoleCalls.push(['log', args.join(' ')]),
      warn: (...args) => consoleCalls.push(['warn', args.join(' ')]),
      error: (...args) => consoleCalls.push(['error', args.join(' ')]),
    },
    document: {
      documentElement: { dataset: { mode } },
      getElementById: () => null,
      createElement: () => ({ style: {}, set src(value) {}, get src() { return ''; } }),
      body: { appendChild: () => {} },
    },
    location: { href: 'http://unit.test/app/', hash: '', reload: () => {} },
    URL,
    TextEncoder,
    TextDecoder,
    crypto: globalThis.crypto,
    performance: globalThis.performance,
    CustomEvent: class CustomEvent {
      constructor(type, init) {
        this.type = type;
        this.detail = init && init.detail;
      }
    },
    navigator: { storage: { persisted: async () => false } },
    atob,
    btoa,
    Blob,
    Response,
    DecompressionStream: globalThis.DecompressionStream,
    indexedDB,
    DOMException: FakeDomException,
    setTimeout,
    clearTimeout,
    // the page timer must not keep the process alive in this test
    setInterval: () => 0,
    clearInterval: () => {},
    addEventListener: (name, listener) => events.push({ name, listener }),
    dispatchEvent: (event) => events.push({ name: event.type, detail: event.detail }),
    fetch: async () => {
      throw new Error('network disabled in the unit test');
    },
    Module: undefined,
  };
  sandbox.window = sandbox;
  sandbox.globalThis = sandbox;
  sandbox.self = sandbox;
  const context = vm.createContext(sandbox);
  vm.runInContext(SOURCE, context, { filename: LOADER });
  // start() awaits the link parameters before creating Module: let it get there.
  await waitFor(() => sandbox.Module !== undefined && sandbox.Module !== null, 3000);

  // The loader replaces window.Module in start(); give it the fake platform.
  sandbox.Module.FS = fakeFs;
  sandbox.Module.pvStore = sandbox.window.DEWebStorage;
  const state = { callMainArgs: null, callMainFiles: null };
  sandbox.Module.callMain = (args) => {
    state.callMainArgs = args;
    state.callMainFiles = fakeFs.listAll();
  };
  return {
    sandbox,
    context,
    store: sandbox.window.DEWebStorage,
    events,
    consoleCalls,
    fs: fakeFs,
    state,
    startRuntime: async () => {
      sandbox.Module.onRuntimeInitialized();
      await waitFor(() => state.callMainArgs !== null, 5000);
    },
  };
}

async function waitFor(predicate, timeoutMs = 3000, intervalMs = 10) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (await predicate()) return true;
    await tick(intervalMs);
  }
  throw new Error('timed out waiting for the loader state machine');
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------
const DB = 'protovirtuo-web-library';
const DATA_ROOT = '/libsdl/designElectronics/designElectronics';
const sha = async (bytes) => {
  const digest = await globalThis.crypto.subtle.digest('SHA-256', bytes);
  return Array.from(new Uint8Array(digest))
    .map((b) => b.toString(16).padStart(2, '0'))
    .join('');
};
const encode = (text) => new TextEncoder().encode(text);
const digestFor = async (entries) => {
  const parts = [];
  let total = 0;
  for (const path of Object.keys(entries).sort()) {
    const data = entries[path];
    const head = encode(`${path}\u0000${data.length}\u0000`);
    parts.push(head, data);
    total += head.length + data.length;
  }
  const all = new Uint8Array(total);
  let at = 0;
  for (const part of parts) {
    all.set(part, at);
    at += part.length;
  }
  return sha(all);
};

async function run() {
  // 1. fresh database: mount is ready with generation 0 and no files.
  {
    const idb = createFakeIndexedDB();
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    assert.equal(loader.store.state, 'ready');
    assert.equal(loader.store.generation, 0);
    assert.deepEqual(loader.fs.listAll(), []);
    assert.ok(loader.state.callMainArgs, 'callMain must run after the mount');
  }



  results.push({ name: 'fresh database: mounts at generation 0 and runs the app', ok: true });
  console.log('PASS fresh database: mounts at generation 0 and runs the app');
  // 2. a seeded database is materialised BEFORE main() runs.
  {
    const idb = createFakeIndexedDB();
    const records = {
      'parts/webprobe.dezpart': { data: encode('{"format":"designElectronics-part"}'), size: 0, mtime: 1 },
      'library/library-root.v1.json': { data: encode('{"root_id":"abc"}'), size: 0, mtime: 1 },
    };
    for (const record of Object.values(records)) record.size = record.data.length;
    const digest = await digestFor(Object.fromEntries(Object.entries(records).map(([k, v]) => [k, v.data])));
    const stores = seedDatabase(idb, DB, records);
    stores.get('meta').set('manifest', { generation: 7, digest, digestAlgo: 'sha256', files: 2, bytes: 40 });
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    assert.equal(loader.store.state, 'ready');
    assert.equal(loader.store.generation, 7, 'the persisted generation is reported');
    assert.equal(loader.store.digest, digest);
    assert.deepEqual(loader.fs.listAll(), ['library/library-root.v1.json', 'parts/webprobe.dezpart']);
    assert.deepEqual(
      loader.state.callMainFiles,
      ['library/library-root.v1.json', 'parts/webprobe.dezpart'],
      'the FS was populated before callMain()',
    );
  }



  results.push({ name: 'seeded database: the persisted tree is materialised before callMain()', ok: true });
  console.log('PASS seeded database: the persisted tree is materialised before callMain()');
  // 3. no IndexedDB (private mode / blocked): typed refusal, the app still runs.
  {
    const idb = createFakeIndexedDB({ throwOnOpen: true });
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    assert.equal(loader.store.state, 'refused');
    assert.equal(loader.store.error.code, 'PERSISTENCE_DENIED');
    assert.ok(loader.state.callMainArgs, 'the app must still start without durable storage');
  }



  results.push({ name: 'IndexedDB unavailable: typed PERSISTENCE_DENIED, the app still starts', ok: true });
  console.log('PASS IndexedDB unavailable: typed PERSISTENCE_DENIED, the app still starts');
  // 4. corrupt snapshot: refused, nothing materialised.
  {
    const idb = createFakeIndexedDB();
    const stores = seedDatabase(idb, DB, { 'parts/x.dezpart': { data: encode('x'), size: 1, mtime: 1 } });
    stores.get('meta').set('manifest', {
      generation: 3,
      digest: 'deadbeef',
      digestAlgo: 'sha256',
      files: 1,
      bytes: 1,
    });
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    assert.equal(loader.store.state, 'refused');
    assert.equal(loader.store.error.code, 'CORRUPT');
    assert.deepEqual(loader.fs.listAll(), [], 'a corrupt snapshot must not become the library');
  }



  results.push({ name: 'corrupt snapshot: refused instead of materialised', ok: true });
  console.log('PASS corrupt snapshot: refused instead of materialised');
  // 5. flush commits one transaction and reports what it wrote.
  {
    const idb = createFakeIndexedDB();
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    loader.fs.writeFile(`${DATA_ROOT}/parts/webprobe.dezpart`, encode('{"a":1}'));
    const receipt = await loader.store.beginFlush(JSON.stringify({ generation: 1, reason: 'import' }));
    assert.equal(receipt.ok, true);
    assert.equal(receipt.generation, 1);
    assert.equal(receipt.files, 1);
    assert.equal(receipt.bytes, 7);
    assert.match(receipt.digest, /^[0-9a-f]{64}$/);
    const dump = idb.dump(DB);
    assert.ok(dump.files['parts/webprobe.dezpart'], 'the file is in IndexedDB');
    assert.equal(dump.manifest.generation, 1);
    assert.equal(dump.manifest.digest, receipt.digest);
  }



  results.push({ name: 'flush: one transaction, reported generation/files/bytes/digest', ok: true });
  console.log('PASS flush: one transaction, reported generation/files/bytes/digest');
  // 6. quota refusal: typed error and NOTHING is committed.
  {
    const idb = createFakeIndexedDB();
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    loader.fs.writeFile(`${DATA_ROOT}/parts/first.dezpart`, encode('one'));
    const first = await loader.store.beginFlush(JSON.stringify({ generation: 1 }));
    assert.equal(first.ok, true);
    const before = idb.dump(DB);
    loader.fs.writeFile(`${DATA_ROOT}/parts/second.dezpart`, encode('two'));
    loader.store.fault.nextFlush = 'quota';
    const refused = await loader.store.beginFlush(JSON.stringify({ generation: 2 }));
    assert.equal(refused.ok, false);
    assert.equal(refused.error.code, 'QUOTA_EXCEEDED');
    const after = idb.dump(DB);
    assert.deepEqual(Object.keys(after.files).sort(), Object.keys(before.files).sort(), 'no partial commit');
    assert.equal(after.manifest.generation, 1, 'the manifest generation must not advance');
  }



  results.push({ name: 'quota refusal: typed error and nothing committed', ok: true });
  console.log('PASS quota refusal: typed error and nothing committed');
  // 7. reload: a second loader instance restores what the first one committed.
  {
    const idb = createFakeIndexedDB();
    const first = await loadLoader({ indexedDB: idb });
    await first.startRuntime();
    first.fs.writeFile(`${DATA_ROOT}/parts/webprobe.dezpart`, encode('{"survives":true}'));
    const receipt = await first.store.beginFlush(JSON.stringify({ generation: 1 }));
    assert.equal(receipt.ok, true);

    const second = await loadLoader({ indexedDB: idb });
    await second.startRuntime();
    assert.equal(second.store.state, 'ready');
    assert.equal(second.store.generation, 1);
    assert.deepEqual(second.fs.listAll(), ['parts/webprobe.dezpart']);
    assert.equal(second.fs.readText('parts/webprobe.dezpart'), '{"survives":true}');
  }



  results.push({ name: 'reload: a second loader restores what the first one committed', ok: true });
  console.log('PASS reload: a second loader restores what the first one committed');
  // 8. a completion that never arrives stays pending (the WASM side turns it
  //    into `unknown`, never into `saved`).
  {
    const idb = createFakeIndexedDB();
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    loader.store.fault.nextFlush = 'timeout';
    const pending = loader.store.beginFlush(JSON.stringify({ generation: 1 }));
    const outcome = await Promise.race([pending.then(() => 'settled'), tick(150).then(() => 'pending')]);
    assert.equal(outcome, 'pending');
  }



  results.push({ name: 'lost completion: the flush promise stays pending (WASM reports unknown)', ok: true });
  console.log('PASS lost completion: the flush promise stays pending (WASM reports unknown)');
  // 9. a published receipt is what the page exposes; a failed one is not "saved".
  {
    const idb = createFakeIndexedDB();
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    loader.store.publishReceipt(
      JSON.stringify({ state: 'committed', saved: true, afterGeneration: 4, digest: 'a'.repeat(64), files: 2, bytes: 10 }),
    );
    assert.equal(loader.store.sync, 'saved');
    assert.equal(loader.store.generation, 4);
    loader.store.publishReceipt(
      JSON.stringify({ state: 'failed', saved: false, afterGeneration: 4, error: { code: 'QUOTA_EXCEEDED', detail: 'x' } }),
    );
    assert.equal(loader.store.sync, 'save-failed');
    assert.equal(loader.store.failureCount, 1);
    assert.equal(loader.store.lastReceipt.saved, false);
  }

  // 9. single-writer CAS: a second tab cannot clear another tab's committed tree.
  {
    const idb = createFakeIndexedDB();
    const tabA = await loadLoader({ indexedDB: idb });
    await tabA.startRuntime();
    const tabB = await loadLoader({ indexedDB: idb });
    await tabB.startRuntime();
    tabA.fs.writeFile(`${DATA_ROOT}/parts/a.dezpart`, encode('a'));
    const receiptA = await tabA.store.beginFlush(JSON.stringify({ generation: 1, reason: 'tab-a' }));
    assert.equal(receiptA.ok, true);
    tabB.fs.writeFile(`${DATA_ROOT}/parts/b.dezpart`, encode('b'));
    const receiptB = await tabB.store.beginFlush(JSON.stringify({ generation: 1, reason: 'tab-b' }));
    assert.equal(receiptB.ok, false);
    assert.equal(receiptB.error.code, 'STALE_GENERATION');
    const dump = idb.dump(DB);
    assert.ok(dump.files['parts/a.dezpart'], 'the first tab keeps its committed file');
    assert.equal(dump.files['parts/b.dezpart'], undefined, 'the stale tab wrote nothing');
    assert.equal(dump.manifest.generation, 1);
  }
  results.push({ name: 'single-writer CAS: a stale tab is refused without deleting committed files', ok: true });
  console.log('PASS single-writer CAS: a stale tab is refused without deleting committed files');

  // 10. an unverifiable digest algorithm fails closed instead of materialising.
  {
    const idb = createFakeIndexedDB();
    seedDatabase(idb, DB, { 'parts/x.dezpart': { data: encode('x'), size: 1, mtime: 1 } }, {
      generation: 2,
      digest: '00112233',
      digestAlgo: 'fnv1a64',
      files: 1,
      bytes: 1,
    });
    const loader = await loadLoader({ indexedDB: idb });
    await loader.startRuntime();
    assert.equal(loader.store.state, 'refused');
    assert.equal(loader.store.error.code, 'DIGEST_UNSUPPORTED');
    assert.deepEqual(loader.fs.listAll(), [], 'an unverifiable snapshot must not become the library');
  }
  results.push({ name: 'unverifiable digest algorithm: fail closed', ok: true });
  console.log('PASS unverifiable digest algorithm: fail closed');

  // 11. the durable root id survives a reload even when nothing else was written.
  {
    const idb = createFakeIndexedDB();
    const first = await loadLoader({ indexedDB: idb });
    await first.startRuntime();
    // The C++ side owns the root identity file; the loader must publish it.
    const rootPath = `${DATA_ROOT}/library/library-root.v1.json`;
    first.fs.writeFile(rootPath, encode(JSON.stringify({ root_id: 'a'.repeat(32) })));
    const receipt = await first.store.beginFlush(JSON.stringify({ generation: 1, reason: 'boot' }));
    assert.equal(receipt.ok, true);
    const second = await loadLoader({ indexedDB: idb });
    await second.startRuntime();
    const restored = JSON.parse(new TextDecoder().decode(second.fs.readFile(rootPath)));
    assert.equal(restored.root_id, 'a'.repeat(32), 'the root id is stable across reloads');
  }
  results.push({ name: 'boot-only session: the durable root id survives a reload', ok: true });
  console.log('PASS boot-only session: the durable root id survives a reload');

  results.push({ name: 'published receipt: committed is saved, failed is not', ok: true });
  console.log('PASS published receipt: committed is saved, failed is not');

  const failed = results.filter((r) => !r.ok).length;
  console.log(`\n${failed === 0 ? 'PASS' : 'FAIL'}: ${results.length - failed}/${results.length} unit checks`);
  process.exit(failed === 0 ? 0 : 1);
}

run().catch((error) => {
  console.error(`FAIL unit runner crashed: ${error && error.stack ? error.stack : error}`);
  process.exit(1);
});

