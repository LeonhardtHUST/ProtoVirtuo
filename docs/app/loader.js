// designElectronics web loader, shared by /app/ (full editor) and /embed/ (viewer).
//
// Link parameters (after #, joined with &):
//   d=<data>       the design itself: deflate-raw + base64url of its compact JSON
//   src=<url>      or a URL of a .dez file (the host must allow CORS, e.g. GitHub raw or a gist)
//   example=<n>    or a built-in example (0-6)
//   view=breadboard|schematic|pcb   start view
//   sim=1          start simulating
//
// Durable library (T16)
// ---------------------
// The editor keeps a user library (imported `.dezpart` models, plus the settings
// and autosave the app writes next to them) in the browser's IndexedDB. The page
// owns the platform half because the app cannot block on asynchronous storage:
//
//   1. before `callMain()` the durable tree is read from IndexedDB and written
//      into the Emscripten FS, so the app's own startup code sees a real folder;
//   2. on every commit the app asks for a flush; we snapshot the FS, put the
//      records and the manifest in one IndexedDB transaction, and only then call
//      back `de_web_storage_flush_complete` — a receipt exists only after the
//      transaction committed;
//   3. failures (quota, blocked/private mode, aborted transactions, lost
//      completions) are reported as typed errors; nothing here ever turns one
//      into "saved".
//
// Publishing:
//   window.DEWebStorage / Module.pvStore — the handshake object (see createLibraryStore)
//   window events: de-web-storage-ready, de-web-storage-receipt
//   <html data-store="..."> attribute — the coarse state, for CSS and tests
//
// The embed viewer mounts nothing: it is read-only and must not touch the
// library, so it keeps working exactly as before.
(function () {
  'use strict';
  const EMBED = document.documentElement.dataset.mode === 'embed';
  const APP_BASE = new URL(EMBED ? '../app/' : './', location.href).href;
  const status = document.getElementById('status');
  const setStatus = (t, isError) => {
    if (!status) return;
    status.textContent = t;
    status.classList.toggle('error', !!isError);
    status.hidden = !t;
  };

  // -------------------------------------------------------------------------
  // Durable library store: IndexedDB half of src/storage/web_storage.h
  // -------------------------------------------------------------------------
  const DB_NAME = 'protovirtuo-web-library';
  const DB_VERSION = 1;
  const STORE_FILES = 'files';
  const STORE_META = 'meta';
  const MANIFEST_KEY = 'manifest';
  // SDL_GetPrefPath() on Emscripten returns /libsdl/<org>/<app>/ (SDL's default
  // SDL_EMSCRIPTEN_PERSISTENT_PATH_STRING). The app verifies this root against
  // its own SDL_GetPrefPath() and fails closed on a mismatch.
  const DEFAULT_DATA_ROOT = '/libsdl/designElectronics/designElectronics';
  const DATA_ROOT = String(
    (typeof window !== 'undefined' && window.PV_WEB_DATA_DIR) || DEFAULT_DATA_ROOT,
  ).replace(/\/+$/, '');
  const MOUNT_TIMEOUT_MS = 15000;
  const FLUSH_TIMEOUT_MS = 12000;
  const TICK_MS = 400;

  function hexOf(bytes) {
    let out = '';
    for (let i = 0; i < bytes.length; i++) out += bytes[i].toString(16).padStart(2, '0');
    return out;
  }

  // Fallback integrity digest for contexts without SubtleCrypto (plain http on
  // a LAN address, for example). The manifest records which algorithm was used,
  // so a snapshot is never verified with a mismatched one.
  function fnv1aHex(bytes) {
    let h = 0xcbf29ce484222325n;
    for (let i = 0; i < bytes.length; i++) {
      h ^= BigInt(bytes[i]);
      h = (h * 0x100000001b3n) & 0xffffffffffffffffn;
    }
    return h.toString(16).padStart(16, '0');
  }

  function concatBytes(parts, total) {
    const out = new Uint8Array(total);
    let at = 0;
    for (const part of parts) {
      out.set(part, at);
      at += part.length;
    }
    return out;
  }

  async function digestBytes(bytes) {
    const subtle = (typeof crypto !== 'undefined' && crypto && crypto.subtle) || null;
    if (subtle) {
      try {
        const digest = await subtle.digest('SHA-256', bytes);
        return { digest: hexOf(new Uint8Array(digest)), algo: 'sha256' };
      } catch (e) {
        // fall through to the fallback
      }
    }
    return { digest: fnv1aHex(bytes), algo: 'fnv1a64' };
  }

  // Manifest bytes: path + NUL + size + NUL + content, in sorted path order.
  // The digest therefore covers names, sizes and contents, not just a count.
  async function digestSnapshot(records) {
    const paths = Array.from(records.keys()).sort();
    const parts = [];
    let total = 0;
    for (const path of paths) {
      const record = records.get(path);
      const head = new TextEncoder().encode(path + '\u0000' + record.size + '\u0000');
      parts.push(head, record.data);
      total += head.length + record.data.length;
    }
    return digestBytes(concatBytes(parts, total));
  }

  function mapStorageError(e, fallback) {
    const name = (e && (e.name || e.code)) || '';
    const message = String((e && e.message) || e || fallback || 'storage error');
    if (name === 'QuotaExceededError' || name === 'NS_ERROR_DOM_QUOTA_REACHED') return { code: 'QUOTA_EXCEEDED', detail: message };
    if (name === 'InvalidStateError' || name === 'UnknownError' || name === 'AbortError') return { code: 'INTERRUPTED', detail: message };
    if (name === 'SecurityError' || name === 'NotAllowedError' || name === 'InvalidAccessError') {
      return { code: 'PERSISTENCE_DENIED', detail: message };
    }
    return { code: fallback || 'WRITE_FAILED', detail: message };
  }

  function withTimeout(promise, ms, onTimeout) {
    if (!ms) return promise;
    return new Promise((resolve, reject) => {
      let done = false;
      const timer = setTimeout(() => {
        if (done) return;
        done = true;
        reject(onTimeout());
      }, ms);
      promise.then(
        (v) => {
          if (done) return;
          done = true;
          clearTimeout(timer);
          resolve(v);
        },
        (e) => {
          if (done) return;
          done = true;
          clearTimeout(timer);
          reject(e);
        },
      );
    });
  }

  function createLibraryStore() {
    const store = {
      version: 1,
      dbName: DB_NAME,
      dbVersion: DB_VERSION,
      dataRoot: DATA_ROOT,
      root: DATA_ROOT, // what C++ checks against its SDL_GetPrefPath()
      state: 'idle', // idle | mounting | ready | refused | disabled
      sync: 'idle', // idle | flushing | saved | save-failed
      persistence: 'unknown',
      supported: typeof indexedDB !== 'undefined' && !!indexedDB,
      generation: 0,
      expectedGeneration: 0, // the generation this page mounted; CAS'd on commit
      digest: '',
      digestAlgo: 'sha256',
      files: 0,
      bytes: 0,
      mountMs: 0,
      error: null,
      lastReceipt: null,
      flushCount: 0,
      failureCount: 0,
      timeoutCount: 0,
      // Test-only failpoints, mirroring StoreOptions::fault on the C++ side:
      // 'quota' | 'write-failed' | 'abort' | 'timeout' | 'mount-denied'.
      fault: { nextFlush: '', nextMount: '' },

      info() {
        return {
          state: store.state,
          sync: store.sync,
          root: store.root,
          dataRoot: store.dataRoot,
          dbName: store.dbName,
          supported: store.supported,
          persistence: store.persistence,
          generation: store.generation,
          digest: store.digest,
          digestAlgo: store.digestAlgo,
          files: store.files,
          bytes: store.bytes,
          mountMs: store.mountMs,
          error: store.error,
          lastReceipt: store.lastReceipt,
          flushCount: store.flushCount,
          failureCount: store.failureCount,
          timeoutCount: store.timeoutCount,
        };
      },

      readError() {
        return store.error;
      },

      // ---- mount: open the database and populate the virtual FS -----------
      async mount() {
        const started = Date.now();
        store.state = 'mounting';
        store.error = null;
        announceState();
        if (EMBED) {
          store.state = 'disabled';
          announceState();
          return store.info();
        }
        const fault = store.fault.nextMount;
        store.fault.nextMount = '';
        if (fault === 'mount-denied') {
          return refuse({ code: 'PERSISTENCE_DENIED', detail: 'mount refused by the test failpoint' });
        }
        if (!store.supported) {
          return refuse({ code: 'PERSISTENCE_DENIED', detail: 'indexedDB is not available in this context' });
        }
        let db;
        try {
          db = await withTimeout(openDatabase(), MOUNT_TIMEOUT_MS, () => ({
            code: 'MOUNT_FAILED',
            detail: 'opening IndexedDB timed out (a blocked upgrade?)',
          }));
        } catch (e) {
          const mapped = e && e.code ? e : mapStorageError(e, 'MOUNT_FAILED');
          return refuse(mapped);
        }
        store._db = db;
        store.persistence = await readPersistence();
        let snapshot = { manifest: null, records: new Map() };
        try {
          snapshot = await readDatabase(db);
        } catch (e) {
          return refuse(mapStorageError(e, 'READ_FAILED'));
        }
        if (snapshot.manifest) {
          const manifest = snapshot.manifest;
          // Verify before materialising: a torn/partial snapshot must not become
          // the library the app trusts. Refuse, keep the records untouched.
          const computed = await digestSnapshot(snapshot.records);
          if (manifest.digest) {
            // Fail closed: a snapshot written with another digest algorithm
            // (an http session opened over https later) must not be trusted
            // unverified just because this page cannot recompute that digest.
            if (manifest.digestAlgo && manifest.digestAlgo !== computed.algo) {
              return refuse({
                code: 'DIGEST_UNSUPPORTED',
                detail: `the persisted snapshot uses ${manifest.digestAlgo}; this page can verify ${computed.algo}`,
              });
            }
            if (manifest.digest !== computed.digest) {
              return refuse({
                code: 'CORRUPT',
                detail: 'the persisted snapshot does not match its manifest digest',
              });
            }
          }
          try {
            materialize(snapshot.records);
          } catch (e) {
            return refuse(mapStorageError(e, 'READ_FAILED'));
          }
          store.generation = Number(manifest.generation) || 0;
          store.expectedGeneration = store.generation;
          store.digest = String(manifest.digest || '');
          store.digestAlgo = String(manifest.digestAlgo || computed.algo);
          store.files = Number(manifest.files) || snapshot.records.size;
          store.bytes = Number(manifest.bytes) || 0;
        }
        store.state = 'ready';
        store.sync = 'idle';
        store.mountMs = Date.now() - started;
        announceState();
        dispatch('de-web-storage-ready', store.info());
        return store.info();
      },

      // ---- flush: snapshot the FS and commit one IndexedDB transaction ---
      // Called through `de_web_storage_flush_complete` by the WASM side; the
      // returned object is the completion payload.
      async beginFlush(requestJson) {
        const started = Date.now();
        let request = {};
        try {
          request = JSON.parse(requestJson) || {};
        } catch (e) {
          request = {};
        }
        const fail = (code, detail) => ({
          ok: false,
          error: { code, detail },
          duration_ms: Date.now() - started,
        });
        if (store.state !== 'ready') return fail('NOT_MOUNTED', 'the durable store is ' + store.state);
        if (!store._db) return fail('NOT_MOUNTED', 'no IndexedDB connection');
        const fault = store.fault.nextFlush;
        store.fault.nextFlush = '';
        if (fault === 'timeout') {
          // Simulate a lost completion: the WASM receipt must become `unknown`,
          // never `saved`.
          store.sync = 'flushing';
          announceState();
          return new Promise(() => {});
        }
        store.sync = 'flushing';
        announceState();
        let snapshot;
        try {
          snapshot = snapshotTree(DATA_ROOT);
        } catch (e) {
          store.sync = 'save-failed';
          announceState();
          return fail('READ_FAILED', String((e && e.message) || e));
        }
        const computed = await digestSnapshot(snapshot);
        const generation = Number(request.generation) || store.generation + 1;
        return await commitSnapshot(snapshot, computed, generation, fault, started);
      },

      // Convenience for the page and for the headless tests: ask the WASM side
      // for a flush and resolve with the receipt it publishes (which is the only
      // thing that can say "saved").
      flush(reason) {
        return new Promise((resolve) => {
          const waiter = { resolve, timer: null };
          store._waiters.push(waiter);
          waiter.timer = setTimeout(() => {
            store.timeoutCount++;
            settleWaiters({
              state: 'unknown',
              saved: false,
              error: { code: 'TIMED_OUT', detail: 'no receipt within ' + FLUSH_TIMEOUT_MS + 'ms' },
            });
          }, FLUSH_TIMEOUT_MS);
          let accepted = 0;
          try {
            accepted = Module.ccall('de_web_library_flush', 'number', ['string'], [String(reason || 'manual')]);
          } catch (e) {
            accepted = 0;
          }
          if (!accepted) settleWaiters({ state: 'failed', saved: false, error: { code: 'NOT_READY', detail: 'the app refused the flush request' } });
        });
      },

      waitForReceipt(ms) {
        return new Promise((resolve) => {
          const waiter = { resolve, timer: null };
          store._waiters.push(waiter);
          waiter.timer = setTimeout(() => {
            store.timeoutCount++;
            settleWaiters({ state: 'unknown', saved: false, error: { code: 'TIMED_OUT', detail: 'no receipt' } });
          }, ms || FLUSH_TIMEOUT_MS);
        });
      },

      // Called by the WASM side (de_js_storage_publish_receipt).
      publishReceipt(receiptJson) {
        let receipt;
        try {
          receipt = JSON.parse(receiptJson);
        } catch (e) {
          return;
        }
        store.lastReceipt = receipt;
        if (receipt.state === 'committed' || receipt.state === 'unchanged') {
          store.sync = 'saved';
          store.generation = Number(receipt.afterGeneration) || store.generation;
          if (receipt.digest) store.digest = String(receipt.digest);
          if (receipt.digestAlgo) store.digestAlgo = String(receipt.digestAlgo);
          if (typeof receipt.files === 'number') store.files = receipt.files;
          if (typeof receipt.bytes === 'number') store.bytes = receipt.bytes;
          store.flushCount++;
        } else {
          store.sync = 'save-failed';
          store.failureCount++;
          if (receipt.error) store.error = receipt.error;
        }
        announceState();
        dispatch('de-web-storage-receipt', receipt);
        settleWaiters(receipt);
      },

      _db: null,
      _waiters: [],
      _tickHandle: null,
    };

    function settleWaiters(receipt) {
      const waiters = store._waiters;
      store._waiters = [];
      for (const waiter of waiters) {
        if (waiter.timer) clearTimeout(waiter.timer);
        try {
          waiter.resolve(receipt);
        } catch (e) {
          /* a failing listener must not break the store */
        }
      }
    }

    function refuse(error) {
      store.state = 'refused';
      store.sync = 'idle';
      store.error = { code: error.code || 'MOUNT_FAILED', detail: error.detail || 'durable storage unavailable' };
      announceState();
      dispatch('de-web-storage-state', store.info());
      return store.info();
    }

    function announceState() {
      try {
        document.documentElement.dataset.store = store.state;
        document.documentElement.dataset.storeSync = store.sync;
      } catch (e) {
        /* not fatal */
      }
    }

    function dispatch(name, detail) {
      try {
        window.dispatchEvent(new CustomEvent(name, { detail }));
      } catch (e) {
        /* CustomEvent missing in very old engines */
      }
    }

    function openDatabase() {
      return new Promise((resolve, reject) => {
        let request;
        try {
          request = indexedDB.open(DB_NAME, DB_VERSION);
        } catch (e) {
          reject({ code: 'PERSISTENCE_DENIED', detail: String((e && e.message) || e) });
          return;
        }
        let settled = false;
        request.onupgradeneeded = () => {
          const db = request.result;
          if (!db.objectStoreNames.contains(STORE_FILES)) db.createObjectStore(STORE_FILES);
          if (!db.objectStoreNames.contains(STORE_META)) db.createObjectStore(STORE_META);
        };
        request.onsuccess = () => {
          if (settled) return;
          settled = true;
          resolve(request.result);
        };
        request.onerror = () => {
          if (settled) return;
          settled = true;
          reject({ code: 'MOUNT_FAILED', detail: String((request.error && request.error.message) || 'indexedDB.open failed') });
        };
        request.onblocked = () => {
          if (settled) return;
          settled = true;
          reject({ code: 'MOUNT_FAILED', detail: 'another tab holds an incompatible version of the store open' });
        };
      });
    }

    function readPersistence() {
      try {
        if (navigator.storage && navigator.storage.persisted) {
          return navigator.storage.persisted().then((p) => (p ? 'persistent' : 'best-effort'), () => 'unknown');
        }
      } catch (e) {
        /* ignore */
      }
      return 'unknown';
    }

    function readDatabase(db) {
      return new Promise((resolve, reject) => {
        let tx;
        try {
          tx = db.transaction([STORE_FILES, STORE_META], 'readonly');
        } catch (e) {
          reject({ code: 'READ_FAILED', detail: String((e && e.message) || e) });
          return;
        }
        const out = { manifest: null, records: new Map() };
        const filesStore = tx.objectStore(STORE_FILES);
        const metaStore = tx.objectStore(STORE_META);
        const metaRequest = metaStore.get(MANIFEST_KEY);
        const keysRequest = filesStore.getAllKeys();
        const valuesRequest = filesStore.getAll();
        tx.oncomplete = () => {
          out.manifest = metaRequest.result || null;
          const keys = keysRequest.result || [];
          const values = valuesRequest.result || [];
          for (let i = 0; i < keys.length; i++) {
            const value = values[i] || {};
            const data = value.data instanceof Uint8Array ? value.data : new Uint8Array(value.data || []);
            out.records.set(String(keys[i]), { data, size: data.length, mtime: Number(value.mtime) || 0 });
          }
          resolve(out);
        };
        tx.onerror = () => reject(mapStorageError(tx.error, 'READ_FAILED'));
        tx.onabort = () => reject(mapStorageError(tx.error, 'READ_FAILED'));
      });
    }

    function materialize(records) {
      const FS = Module.FS;
      if (!FS) throw Object.assign(new Error('Module.FS is not available'), { code: 'UNSUPPORTED' });
      for (const [path, record] of records) {
        const full = DATA_ROOT + '/' + path;
        const slash = full.lastIndexOf('/');
        if (slash > 0) FS.mkdirTree(full.slice(0, slash));
        FS.writeFile(full, record.data);
      }
    }

    function snapshotTree(root) {
      const FS = Module.FS;
      if (!FS) throw Object.assign(new Error('Module.FS is not available'), { code: 'UNSUPPORTED' });
      const out = new Map();
      const walk = (dir, relative) => {
        let names = [];
        try {
          names = FS.readdir(dir);
        } catch (e) {
          return;
        }
        names.sort();
        for (const name of names) {
          if (name === '.' || name === '..') continue;
          const full = dir + '/' + name;
          const child = relative ? relative + '/' + name : name;
          const info = FS.stat(full);
          if (FS.isDir(info.mode)) walk(full, child);
          else if (FS.isFile(info.mode)) {
            const data = FS.readFile(full);
            out.set(child, { data, size: data.length, mtime: info.mtime ? Number(info.mtime) : 0 });
          }
        }
      };
      walk(root, '');
      return out;
    }

    function commitSnapshot(snapshot, computed, generation, fault, started) {
      return new Promise((resolve) => {
        const fail = (code, detail) => ({
          ok: false,
          error: { code, detail },
          duration_ms: Date.now() - started,
        });
        let tx;
        try {
          tx = store._db.transaction([STORE_FILES, STORE_META], 'readwrite');
        } catch (e) {
          store.sync = 'save-failed';
          announceState();
          resolve(fail('WRITE_FAILED', String((e && e.message) || e)));
          return;
        }
        const injected = fault === 'quota' || fault === 'write-failed' || fault === 'abort';
        // Single-writer precondition: another tab may have committed a newer
        // generation since this page mounted. Clearing the whole tree then
        // would silently delete that tab's parts, so compare inside the same
        // readwrite transaction and abort as STALE_GENERATION on a mismatch.
        let stale = false;
        try {
          const metaStore = tx.objectStore(STORE_META);
          const head = metaStore.get(MANIFEST_KEY);
          head.onsuccess = () => {
            const current = head.result;
            const currentGeneration = current ? Number(current.generation) || 0 : 0;
            if (currentGeneration !== store.expectedGeneration) {
              stale = true;
              store.sync = 'save-failed';
              announceState();
              try { tx.abort(); } catch (e) { /* already settling */ }
              resolve(fail('STALE_GENERATION',
                           `another session committed generation ${currentGeneration}; this page held ${store.expectedGeneration}`));
              return;
            }
            try {
              const filesStore = tx.objectStore(STORE_FILES);
              let bytes = 0;
              filesStore.clear();
              for (const [path, record] of snapshot) {
                filesStore.put({ data: record.data, size: record.size, mtime: record.mtime }, path);
                bytes += record.size;
              }
              metaStore.put(
                {
                  generation,
                  digest: computed.digest,
                  digestAlgo: computed.algo,
                  files: snapshot.size,
                  bytes,
                  savedAt: Date.now(),
                  rootId: null,
                },
                MANIFEST_KEY,
              );
              if (injected) tx.abort(); // the whole transaction rolls back
            } catch (e) {
              store.sync = 'save-failed';
              announceState();
              resolve(fail('WRITE_FAILED', String((e && e.message) || e)));
            }
          };
          head.onerror = () => {
            store.sync = 'save-failed';
            announceState();
            resolve(fail('READ_FAILED', 'could not read the snapshot head inside the commit transaction'));
          };
        } catch (e) {
          store.sync = 'save-failed';
          announceState();
          resolve(fail('WRITE_FAILED', String((e && e.message) || e)));
          return;
        }
        tx.oncomplete = () => {
          let bytes = 0;
          for (const record of snapshot.values()) bytes += record.size;
          store.generation = generation;
          store.expectedGeneration = generation;
          store.digest = computed.digest;
          store.digestAlgo = computed.algo;
          store.files = snapshot.size;
          store.bytes = bytes;
          store.sync = 'saved';
          announceState();
          resolve({
            ok: true,
            generation,
            files: snapshot.size,
            bytes,
            digest: computed.digest,
            digestAlgo: computed.algo,
            duration_ms: Date.now() - started,
          });
        };
        tx.onabort = () => {
          if (stale) return; // the CAS failure already resolved with its own code
          store.sync = 'save-failed';
          announceState();
          const error = injected
            ? fault === 'quota'
              ? { code: 'QUOTA_EXCEEDED', detail: 'simulated quota refusal (test failpoint)' }
              : { code: 'WRITE_FAILED', detail: 'simulated transaction abort (test failpoint)' }
            : mapStorageError(tx.error, 'WRITE_FAILED');
          resolve({ ok: false, error, duration_ms: Date.now() - started });
        };
        tx.onerror = () => {
          /* onabort carries the failure; keep the transaction settling */
        };
      });
    }

    return store;
  }

  const libraryStore = createLibraryStore();
  window.DEWebStorage = libraryStore;

  // -------------------------------------------------------------------------
  // Link parameters
  // -------------------------------------------------------------------------
  function params() {
    const out = {};
    for (const part of location.hash.replace(/^#/, '').split('&')) {
      if (!part) continue;
      const i = part.indexOf('=');
      const k = i < 0 ? part : part.slice(0, i);
      const v = i < 0 ? '' : part.slice(i + 1);
      out[k] = k === 'd' ? v : decodeURIComponent(v);
    }
    return out;
  }

  async function inflate(b64url) {
    let b64 = b64url.replace(/-/g, '+').replace(/_/g, '/');
    while (b64.length % 4) b64 += '=';
    const bytes = Uint8Array.from(atob(b64), c => c.charCodeAt(0));
    const stream = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('deflate-raw'));
    return await new Response(stream).text();
  }

  async function designText(p) {
    if (p.d) return await inflate(p.d);
    if (p.src) {
      const r = await fetch(p.src);
      if (!r.ok) throw new Error('Could not load ' + p.src + ' (' + r.status + ')');
      return await r.text();
    }
    return null;
  }

  let storeTimer = null;
  function startStoreTimer() {
    if (storeTimer || EMBED) return;
    storeTimer = setInterval(() => {
      try {
        if (typeof Module !== 'undefined' && Module && Module.ccall) Module.ccall('de_web_library_tick', null, [], []);
      } catch (e) {
        /* the app is gone; nothing to tick */
      }
    }, TICK_MS);
  }

  async function start() {
    const p = params();
    let text = null;
    try {
      setStatus('Loading…');
      text = await designText(p);
    } catch (e) {
      setStatus('Could not open the design: ' + e.message, true);
      if (EMBED) return;
    }
    const args = [];
    if (EMBED) {
      args.push('--embed');
      // "Open in editor" opens the same design in the full web app
      const keep = location.hash.replace(/^#/, '').split('&').filter(s => /^(d|src|example)=/.test(s)).join('&');
      args.push('--editor-url', new URL('../app/', location.href).href + (keep ? '#' + keep : ''));
    }
    if (p.view) args.push('--view', p.view === 'schematic' ? 'sch' : p.view);
    if (p.sim === '1') args.push('--sim');
    if (p.example !== undefined && !text) args.push('--load-example', String(parseInt(p.example, 10) || 0));

    window.Module = {
      canvas: document.getElementById('canvas'),
      locateFile: f => APP_BASE + f,
      print: t => console.log(t),
      printErr: t => console.warn(t),
      onRuntimeInitialized() {
        // The durable library is populated *before* main() runs: the app's own
        // startup then reads a real folder (settings, part models) instead of
        // waiting for asynchronous storage it cannot await.
        (async () => {
          Module.pvStore = libraryStore;
          try {
            await libraryStore.mount();
          } catch (e) {
            console.warn('designElectronics: durable library unavailable', e);
          }
          if (libraryStore.state === 'refused') {
            console.warn(
              'designElectronics: no durable library (' +
                (libraryStore.error ? libraryStore.error.code : 'unknown') +
                '). Imported parts will not survive a reload.',
            );
          }
          startStoreTimer();
          try {
            window.addEventListener('pagehide', () => {
              try {
                Module.ccall('de_web_library_flush', 'number', ['string'], ['pagehide']);
              } catch (e) {
                /* best effort: the tab is going away */
              }
            });
          } catch (e) {
            /* not fatal */
          }
          if (text !== null) {
            Module.FS.writeFile('/design.dez', text);
            args.push('/design.dez');
          }
          setStatus('');
          Module.callMain(args);
        })();
      },
    };
    const s = document.createElement('script');
    s.src = APP_BASE + 'designElectronics.js';
    s.onerror = () => setStatus('Could not load the app.', true);
    document.body.appendChild(s);
  }

  // a new link in the address bar (e.g. pasted) reloads the design
  window.addEventListener('hashchange', () => location.reload());
  start();
})();
