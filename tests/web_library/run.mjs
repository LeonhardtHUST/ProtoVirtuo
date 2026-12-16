// Headless browser test for the Web durable library (T16).
//
// What it proves, against the *real* built Web app (ProtoVirtuo.js/.wasm/
// .data) in a real headless Chromium:
//
//   1. boot:        the page mounts IndexedDB, populates the FS *before* main()
//                   and the app reports a ready library root;
//   2. import:      a real import path (`de_web_opened` on a .dezpart, the same
//                   entry point the file picker uses) installs the model, and the
//                   flush receipt is only `committed` after IndexedDB committed;
//   3. reload:      the same context reloads, the model is still there and the
//                   reported generation/digest equal the committed receipt;
//   4. quota:       a refused transaction reports a typed failure, never "saved",
//                   leaves the generation unchanged and writes nothing; the retry
//                   then commits and survives a reload;
//   5. lost write:  a completion that never arrives becomes `unknown`, not saved;
//   6. refused:     a context with IndexedDB blocked reports PERSISTENCE_DENIED,
//                   still loads the app and never claims a save;
//   7. download:    Ctrl+S downloads the design; a fresh page reopens the
//                   downloaded file through the loader's #src= path.
//
// Usage:
//   node tests/web_library/run.mjs [--build <dir>] [--evidence <dir>]
// Environment:
//   PV_WEB_BUILD      build directory with the three Web artifacts
//                     (default: <repo>/.agents/build/pv-t16-web)
//   PV_WEB_EVIDENCE   where JSON/PNG evidence is written
//                     (default: <repo>/.agents/evidence/protovirtuo/t16-web)
//   CHROME_PATH       Chromium/Chrome executable (default: auto-detect)
//   PV_WEB_KEEP=1     keep the scratch profile/site for inspection
import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { browserVersion, Connection, findChrome, launchChrome, Page } from './lib/cdp.mjs';
import { serveDirectory } from './lib/server.mjs';

const HERE = path.dirname(fileURLToPath(import.meta.url));
const REPO = path.resolve(HERE, '../..');
const APP_INDEX = path.join(REPO, 'docs/app/index.html');
const APP_LOADER = path.join(REPO, 'docs/app/loader.js');
const FIXTURE_PART = path.join(HERE, 'fixtures/web-probe.dezpart');

// A git worktree has its own root; the shared build/evidence dirs live in the
// main repository, so resolve that instead of assuming this checkout owns them.
function mainRepoRoot() {
  const result = spawnSync('git', ['-C', REPO, 'rev-parse', '--path-format=absolute', '--git-common-dir'], {
    encoding: 'utf8',
  });
  if (result.status === 0 && result.stdout.trim()) return path.dirname(path.resolve(result.stdout.trim()));
  return REPO;
}
const MAIN_REPO = mainRepoRoot();

function parseArgs(argv) {
  const out = { build: process.env.PV_WEB_BUILD || path.join(MAIN_REPO, '.agents/build/pv-t16-web') };
  out.evidence =
    process.env.PV_WEB_EVIDENCE || path.join(MAIN_REPO, '.agents/evidence/protovirtuo/t16-web');
  for (let i = 2; i < argv.length; i++) {
    if (argv[i] === '--build') out.build = path.resolve(argv[++i]);
    else if (argv[i] === '--evidence') out.evidence = path.resolve(argv[++i]);
  }
  return out;
}

const args = parseArgs(process.argv);
const artifacts = ['ProtoVirtuo.js', 'ProtoVirtuo.wasm', 'ProtoVirtuo.data'].map((name) => path.join(args.build, name));

function sha256File(file) {
  return crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');
}

function uname() {
  const out = spawnSync('uname', ['-a'], { encoding: 'utf8' });
  return out.status === 0 ? out.stdout.trim() : 'unavailable';
}

// A hard ceiling for the whole run: a wedged browser must fail the run, not
// keep a process alive. The timer is cleared by finish().
const RUN_DEADLINE_MS = Number(process.env.PV_WEB_DEADLINE_MS || 240000);
let watchdog = null;

const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// Bounds any promise (page work, downloads, process teardown) so a single stuck
// step can never hang the suite.
function deadline(promise, ms, what) {
  let timer = null;
  return Promise.race([
    promise.finally(() => clearTimeout(timer)),
    new Promise((resolve, reject) => {
      timer = setTimeout(() => reject(new Error(`${what} did not finish within ${ms}ms`)), ms);
      timer.unref?.();
    }),
  ]);
}

const results = [];
function check(name, ok, detail) {
  const entry = { name, ok: !!ok, detail };
  results.push(entry);
  const status = entry.ok ? 'PASS' : 'FAIL';
  console.log(`${status} ${name}${detail === undefined ? '' : ` — ${typeof detail === 'string' ? detail : JSON.stringify(detail)}`}`);
  return entry.ok;
}

function blocked(reason) {
  results.push({ name: 'environment', ok: false, blocked: true, detail: reason });
  console.log(`BLOCKED ${reason}`);
  finish(2);
}

function finish(code) {
  if (watchdog) clearTimeout(watchdog);
  watchdog = null;
  const summary = {
    startedAt: dateStamp(),
    finishedAt: dateStamp(),
    environment,
    results,
    exitCode: code,
  };
  const file = path.join(args.evidence, 'result.json');
  fs.mkdirSync(args.evidence, { recursive: true });
  fs.writeFileSync(file, `${JSON.stringify(summary, null, 2)}\n`);
  console.log(`\nevidence: ${file}`);
  const failed = results.filter((r) => !r.ok).length;
  console.log(`${failed === 0 ? 'PASS' : 'FAIL'}: ${results.length - failed}/${results.length} checks`);
  process.exit(code);
}

const started = Date.now();
function dateStamp() {
  return new Date().toISOString();
}

const environment = {
  task: 'T16',
  uname: uname(),
  node: process.version,
  platform: process.platform,
  arch: process.arch,
  headless: true,
  build: args.build,
  evidence: args.evidence,
  artifacts: {},
  chrome: null,
  servedOrigin: null,
  scratch: null,
};

function artifactInfo() {
  for (const file of artifacts) {
    if (!fs.existsSync(file)) {
      blocked(`missing Web artifact: ${file} (build with emcmake cmake ... && cmake --build ...)`);
    }
    environment.artifacts[path.basename(file)] = {
      path: file,
      bytes: fs.statSync(file).size,
      sha256: sha256File(file),
    };
  }
}

async function main() {
  artifactInfo();
  const chromePath = findChrome();
  if (!chromePath) blocked('no Chromium/Chrome executable (set CHROME_PATH)');
  environment.chrome = { executable: chromePath, version: null, executablePath: chromePath };

  // Scratch: isolated site copy + isolated browser profile + isolated downloads.
  const scratch = fs.mkdtempSync(path.join(os.tmpdir(), 'pv-t16-web-'));
  environment.scratch = scratch;
  const site = path.join(scratch, 'site');
  const profile = path.join(scratch, 'profile');
  const downloads = path.join(scratch, 'downloads');
  const shots = path.join(args.evidence, 'screenshots');
  for (const dir of [path.join(site, 'app'), profile, downloads, shots]) fs.mkdirSync(dir, { recursive: true });
  fs.copyFileSync(APP_INDEX, path.join(site, 'app/index.html'));
  fs.copyFileSync(APP_LOADER, path.join(site, 'app/loader.js'));
  fs.mkdirSync(path.join(site, 'embed'), { recursive: true });
  fs.copyFileSync(path.join(REPO, 'docs/embed/index.html'), path.join(site, 'embed/index.html'));
  for (const file of artifacts) fs.copyFileSync(file, path.join(site, 'app', path.basename(file)));

  const server = await serveDirectory(site);
  environment.servedOrigin = server.origin;
  const appUrl = `${server.origin}/app/`;

  const chrome = await launchChrome({ userDataDir: profile, executable: chromePath });
  watchdog = setTimeout(() => {
    console.error(`FAIL watchdog: the run exceeded ${RUN_DEADLINE_MS}ms; tearing the browser down`);
    results.push({ name: 'runner deadline', ok: false, detail: `exceeded ${RUN_DEADLINE_MS}ms` });
    try {
      chrome.proc.kill('SIGKILL');
    } catch (error) {
      /* already gone */
    }
    try {
      finish(1);
    } catch (error) {
      process.exit(1);
    }
  }, RUN_DEADLINE_MS);
  let connection = null;
  let page = null;
  const pages = [];
  try {
    const version = await browserVersion(chrome.port);
    environment.chrome.version = version.Browser;
    environment.chrome.protocol = version['Protocol-Version'];
    environment.chrome.userAgent = version['User-Agent'];
    connection = await Connection.open(version.webSocketDebuggerUrl);
    await connection.send('Browser.setDownloadBehavior', {
      behavior: 'allow',
      downloadPath: downloads,
      eventsEnabled: true,
    });

    const openPage = async (options = {}) => {
      const created = await Page.create(connection, options);
      pages.push(created);
      return created;
    };
    const info = async (target = page) =>
      JSON.parse(await target.evaluate(`Module.ccall('de_web_storage_info', 'string', [], [])`));
    const independentStore = async (target = page) =>
      target.evaluate(`(async () => {
        const db = await new Promise((resolve, reject) => {
          const request = indexedDB.open('protovirtuo-web-library', 1);
          request.onsuccess = () => resolve(request.result);
          request.onerror = () => reject(request.error);
        });
        const snapshot = await new Promise((resolve, reject) => {
          const tx = db.transaction(['files', 'meta'], 'readonly');
          const manifest = tx.objectStore('meta').get('manifest');
          const keys = tx.objectStore('files').getAllKeys();
          tx.oncomplete = () => resolve({ manifest: manifest.result || null, keys: keys.result || [] });
          tx.onerror = () => reject(tx.error);
        });
        db.close();
        return snapshot;
      })()`);

    // ---------------------------------------------------------------- 1. boot
    page = await openPage();
    await page.navigate(appUrl, { waitUntil: 'load' });
    let ready = null;
    try {
      ready = await page.waitForAppReady({ timeoutMs: 90000 });
      check('boot: app reports ready after the pre-run FS population', true, {
        storageState: ready.storage.state,
        generation: ready.storage.generation,
        persistence: ready.storage.persistence,
        root: ready.storage.root,
        pageRoot: ready.storage.dataRoot,
        mountMs: ready.storage.mountMs,
      });
    } catch (error) {
      await page.screenshot(path.join(shots, 'fail-boot.png'));
      check('boot: app reports ready after the pre-run FS population', false, error.message);
      throw error;
    }
    // The loader can start its first IndexedDB flush between two CDP calls.
    // Wait for that transient state to settle, still rejecting terminal errors.
    const settledInfo = (target) => target.waitFor(
      `(() => {
        const info = JSON.parse(Module.ccall('de_web_storage_info','string',[],[]));
        return info.storage.state === 'flushing' ? false : info;
      })()`,
      { timeoutMs: 30000, description: 'the library to finish its startup flush' },
    );
    const bootInfo = await settledInfo(page);
    check('boot: store is mounted and the library root exists', bootInfo.storage.state === 'ready', bootInfo.storage.state);
    check('boot: page mounted the same data dir SDL reported', bootInfo.storage.root.startsWith(bootInfo.storage.dataRoot), {
      root: bootInfo.storage.root,
      dataDir: bootInfo.storage.dataRoot,
    });
    check('boot: durable root identity is present', /^[0-9a-f]{32}$/.test(bootInfo.storage.rootId), bootInfo.storage.rootId);
    check(
      'boot: persistence mode is reported',
      ['persistent', 'best-effort', 'unknown'].includes(bootInfo.storage.persistence),
      bootInfo.storage.persistence,
    );
    check(
      'boot: library root files were created',
      bootInfo.library.files.some((f) => f.path === 'library/library-root.v1.json'),
      bootInfo.library.files.map((f) => f.path),
    );
    check('boot: no user part installed yet', (bootInfo.library.parts || []).length === 0, bootInfo.library.parts);
    await page.screenshot(path.join(shots, '01-boot.png'));

    // 1a. a boot-only session publishes its durable root identity: no user write
    // happens before the reload, so a regenerated id would prove the root file
    // was never committed.
    {
      const bootStorage = await page.waitFor(
        `(() => {
           const i = JSON.parse(Module.ccall('de_web_storage_info','string',[],[]));
           const r = i.storage.lastReceipt;
           return i.storage.generation >= 1 && r && r.state === 'committed' ? i.storage : false;
         })()`,
        { timeoutMs: 30000, description: 'the boot flush that publishes the durable root id' },
      );
      await page.reload();
      const reloaded = await page.waitForAppReady({ timeoutMs: 90000 });
      check(
        'boot: the durable root id survives a reload with no user writes',
        reloaded.storage.rootId === bootStorage.rootId,
        { before: bootStorage.rootId, after: reloaded.storage.rootId, generation: reloaded.storage.generation,
          receipt: reloaded.storage.lastReceipt || null },
      );
    }

    // ------------------------------------- 1b. the embed viewer stays read-only
    const embedPage = await openPage();
    await embedPage.navigate(`${server.origin}/embed/#example=0`, { waitUntil: 'load' });
    let embedReady = null;
    try {
      embedReady = await embedPage.waitForAppReady({ timeoutMs: 90000 });
    } catch (error) {
      await embedPage.screenshot(path.join(shots, 'fail-embed.png'));
      check('embed: the shared loader still starts the read-only viewer', false, error.message);
    }
    if (embedReady) {
      check('embed: the shared loader still starts the read-only viewer', embedReady.app.embedMode === true, embedReady.app);
      check('embed: the viewer mounts no durable store', embedReady.storage.state === 'disabled', embedReady.storage.state);
      const embedShot = path.join(shots, '01b-embed-viewer.png');
      await embedPage.screenshot(embedShot);
      check('embed: the viewer renders frames', fs.statSync(embedShot).size > 5000, fs.statSync(embedShot).size);
    }
    // Chrome throttles background tabs (requestAnimationFrame stops), and the
    // app's frame loop is what runs queued main-thread work. Close the viewer and
    // bring the editor back to the front before driving it.
    await embedPage.close();
    await connection.send('Page.bringToFront', {}, page.sessionId);
    await sleep(300);

    // ------------------------------------------------------ 2. import resource
    const fixtureText = fs.readFileSync(FIXTURE_PART, 'utf8');
    await page.evaluate(`(async () => {
      Module.FS.writeFile('/tmp/web_probe.dezpart', new TextEncoder().encode(${JSON.stringify(fixtureText)}));
      Module.ccall('de_web_opened', null, ['string'], ['/tmp/web_probe.dezpart']);
      return true;
    })()`);
    let imported = false;
    try {
      await page.waitFor(
        `(() => { const i = JSON.parse(Module.ccall('de_web_storage_info','string',[],[])); return (i.library.parts||[]).some(p => p.type === 'webprobe') ? true : false; })()`,
        { timeoutMs: 20000, description: 'the imported part model to appear in the library' },
      );
      imported = true;
    } catch (error) {
      await page.screenshot(path.join(shots, 'fail-import.png'));
      check('import: the .dezpart installs through the real import path', false, error.message);
    }
    if (imported) {
      const afterImport = await info();
      const part = (afterImport.library.parts || []).find((p) => p.type === 'webprobe');
      check('import: the .dezpart installs through the real import path', !!part, part);
      check(
        'import: the model file is inside the durable tree',
        afterImport.library.files.some((f) => f.path === 'parts/webprobe.dezpart'),
        afterImport.library.files.map((f) => f.path),
      );
      const receipt = await page.waitFor(
        `(() => { const r = JSON.parse(Module.ccall('de_web_storage_info','string',[],[])).storage.lastReceipt; return r && (r.state === 'committed' || r.state === 'unchanged') ? r : false; })()`,
        { timeoutMs: 20000, description: 'a committed flush receipt for the import' },
      );
      check('import: flush receipt is committed', receipt.state === 'committed', receipt);
      check('import: receipt only claims saved with a published generation', receipt.saved === true && receipt.afterGeneration >= 1, {
        saved: receipt.saved,
        generation: receipt.generation,
      });
      check('import: receipt carries a content digest', /^[0-9a-f]{16,64}$/.test(receipt.digest || ''), {
        digest: receipt.digest,
        algo: receipt.digestAlgo,
      });
      const store = await independentStore();
      check(
        'import: IndexedDB itself contains the committed manifest and the part',
        store.manifest &&
          store.manifest.generation === receipt.afterGeneration &&
          store.keys.includes('parts/webprobe.dezpart'),
        { manifest: store.manifest, keys: store.keys },
      );
      environment.committedGeneration = receipt.afterGeneration;
      environment.committedDigest = receipt.digest;
      await page.screenshot(path.join(shots, '02-imported.png'));
    }

    // ------------------------------------------------- 3. reload persistence
    const beforeReload = await info();
    await page.reload({ timeoutMs: 60000 });
    let reloaded = null;
    try {
      reloaded = await page.waitForAppReady({ timeoutMs: 90000 });
    } catch (error) {
      await page.screenshot(path.join(shots, 'fail-reload.png'));
      check('reload: the app comes back after a same-context reload', false, error.message);
    }
    if (reloaded) {
      const afterReload = await settledInfo(page);
      check('reload: the app comes back after a same-context reload', afterReload.storage.state === 'ready', afterReload.storage.state);
      check(
        'reload: the imported part is still in the library',
        (afterReload.library.parts || []).some((p) => p.type === 'webprobe'),
        afterReload.library.parts,
      );
      check(
        'reload: the persisted generation matches the committed receipt',
        afterReload.storage.generation === beforeReload.storage.lastReceipt.afterGeneration,
        {
          before: beforeReload.storage.lastReceipt.afterGeneration,
          after: afterReload.storage.generation,
        },
      );
      check(
        'reload: the persisted digest matches the committed receipt',
        afterReload.storage.digest === beforeReload.storage.lastReceipt.digest,
        { before: beforeReload.storage.lastReceipt.digest, after: afterReload.storage.digest },
      );
      check(
        'reload: the library root identity survived the reload',
        afterReload.storage.rootId === beforeReload.storage.rootId,
        { before: beforeReload.storage.rootId, after: afterReload.storage.rootId },
      );
      await page.screenshot(path.join(shots, '03-reloaded.png'));
    }

    // ------------------------------------------------------ 4. quota refusal
    const quotaGeneration = (await info()).storage.generation;
    await page.evaluate(`(async () => {
      Module.pvStore.fault.nextFlush = 'quota';
      // A durable-tree write the app would normally make (the library's own
      // directory keeps this out of any business flow).
      Module.FS.writeFile(Module.pvStore.dataRoot + '/quota_probe.txt', new TextEncoder().encode('quota'));
      return true;
    })()`);
    const quotaReceipt = await page.evaluate(`Module.pvStore.flush('quota-test')`);
    check(
      'quota: a refused transaction is a typed failure',
      quotaReceipt && quotaReceipt.saved === false && quotaReceipt.state === 'failed' && quotaReceipt.error && quotaReceipt.error.code === 'QUOTA_EXCEEDED',
      quotaReceipt,
    );
    const afterQuota = await info();
    check('quota: the store does not claim a save', afterQuota.storage.lastReceipt.saved === false, afterQuota.storage.lastReceipt);
    check('quota: the generation did not advance', afterQuota.storage.generation === quotaGeneration, {
      before: quotaGeneration,
      after: afterQuota.storage.generation,
    });
    check('quota: the store reports the failed state', afterQuota.storage.state === 'flush-failed', afterQuota.storage.state);
    const storeAfterQuota = await independentStore();
    check(
      'quota: the refused write never reached IndexedDB',
      !storeAfterQuota.keys.includes('quota_probe.txt') &&
        storeAfterQuota.manifest.generation === quotaGeneration,
      { keys: storeAfterQuota.keys, manifest: storeAfterQuota.manifest },
    );
    await page.screenshot(path.join(shots, '04-quota-refused.png'));

    // ----------------------------------------------- 5. retry commits for real
    const retryReceipt = await page.evaluate(`Module.pvStore.flush('retry-after-quota')`);
    check(
      'retry: the same tree commits after the refusal clears',
      retryReceipt && retryReceipt.saved === true && retryReceipt.state === 'committed',
      retryReceipt,
    );
    const storeAfterRetry = await independentStore();
    check(
      'retry: IndexedDB now holds the previously refused file',
      storeAfterRetry.keys.includes('quota_probe.txt'),
      { keys: storeAfterRetry.keys, generation: storeAfterRetry.manifest && storeAfterRetry.manifest.generation },
    );
    await page.reload({ timeoutMs: 60000 });
    await page.waitForAppReady({ timeoutMs: 90000 });
    const restored = await page.evaluate(
      `(async () => { try { const data = Module.FS.readFile(Module.pvStore.dataRoot + '/quota_probe.txt'); return new TextDecoder().decode(data); } catch (e) { return ''; } })()`,
    );
    check('retry: the committed file is materialised again after a reload', restored === 'quota', restored);

    // ------------------------------------------ 6. lost completion -> unknown
    const lostGeneration = (await info()).storage.generation;
    await page.evaluate(`(async () => {
      Module.pvStore.fault.nextFlush = 'timeout';
      Module.FS.writeFile(Module.pvStore.dataRoot + '/lost_probe.txt', new TextEncoder().encode('lost'));
      Module.pvStore.flush('lost-completion');
      return true;
    })()`);
    let unknownReceipt = null;
    try {
      unknownReceipt = await page.waitFor(
        `(() => { const r = JSON.parse(Module.ccall('de_web_storage_info','string',[],[])).storage.lastReceipt; return r && r.state === 'unknown' ? r : false; })()`,
        { timeoutMs: 25000, description: 'the flush timeout to be reported as unknown' },
      );
    } catch (error) {
      await page.screenshot(path.join(shots, 'fail-unknown.png'));
    }
    check(
      'lost completion: a missing commit becomes unknown, never saved',
      unknownReceipt && unknownReceipt.state === 'unknown' && unknownReceipt.saved === false,
      unknownReceipt,
    );
    const afterLost = await info();
    check('lost completion: the generation did not advance for the lost write', afterLost.storage.generation === lostGeneration, {
      before: lostGeneration,
      after: afterLost.storage.generation,
    });
    check('lost completion: timeouts are counted separately from failures', afterLost.storage.timeoutCount >= 1, {
      timeouts: afterLost.storage.timeoutCount,
      failures: afterLost.storage.failureCount,
    });
    const recoveryReceipt = await page.evaluate(`Module.pvStore.flush('after-lost-completion')`);
    check(
      'lost completion: the store is usable again and commits',
      recoveryReceipt && recoveryReceipt.saved === true,
      recoveryReceipt,
    );

    // -------------------------------------- 7. persistence denied (no IndexedDB)
    const deniedContext = await connection.send('Target.createBrowserContext', { disposeOnDetach: true });
    const deniedInit = `(() => {
      try {
        IDBFactory.prototype.open = function () { throw new DOMException('storage blocked by policy', 'SecurityError'); };
      } catch (e) {}
    })();`;
    const deniedPage = await openPage({ browserContextId: deniedContext.browserContextId, initScript: deniedInit });
    await deniedPage.navigate(appUrl, { waitUntil: 'load' });
    let deniedInfo = null;
    try {
      deniedInfo = await deniedPage.waitForAppReady({ timeoutMs: 90000 });
    } catch (error) {
      await deniedPage.screenshot(path.join(shots, 'fail-denied.png'));
      check('refused: the app still loads with IndexedDB blocked', false, error.message);
    }
    if (deniedInfo) {
      check('refused: the app still loads with IndexedDB blocked', deniedInfo.app.startupCompleted === true, deniedInfo.app);
      const deniedState = await deniedPage.evaluate(`Module.pvStore.state`);
      check('refused: the page store reports refused', deniedState === 'refused', deniedState);
      check(
        'refused: the refusal is typed as PERSISTENCE_DENIED',
        deniedInfo.storage.state === 'refused' && deniedInfo.storage.error && deniedInfo.storage.error.code === 'PERSISTENCE_DENIED',
        deniedInfo.storage.error,
      );
      const deniedFlush = await deniedPage.evaluate(`Module.pvStore.flush('denied-wheel')`);
      check(
        'refused: a flush request never claims a save',
        deniedFlush && deniedFlush.saved === false && deniedFlush.state !== 'committed',
        deniedFlush,
      );
      await deniedPage.screenshot(path.join(shots, '05-persistence-denied.png'));
    }

    // ---------------------------------------------- 8. download and reopen it
    // Exercise the same click routing and requirement editor as the native app.
    // Start with a single half+ board and no connections.
    const routeFixture = JSON.parse(fs.readFileSync(path.join(REPO, 'examples/LED_with_battery.dez'), 'utf8'));
    routeFixture.parts = routeFixture.parts.filter(p => p.label === 'BB1');
    routeFixture.resources = routeFixture.resources.filter(r => r.id === 'breadboard-half-plus');
    routeFixture.wires = [];
    routeFixture.notes = [];
    routeFixture.title = 'Routing and specs';
    fs.writeFileSync(path.join(site, 'app/routing.pvt'), JSON.stringify(routeFixture));
    const editor = await openPage();
    await editor.navigate(`${appUrl}#src=routing.pvt`, { waitUntil: 'load' });
    const routeInfo = await editor.waitForAppReady({ timeoutMs: 90000 });
    check('route: fixture opened', routeInfo.app.title === routeFixture.title && routeInfo.app.wires === 0, routeInfo.app);
    await connection.send('Emulation.setDeviceMetricsOverride',
      { width: 1280, height: 800, deviceScaleFactor: 1, mobile: false }, editor.sessionId);
    await editor.waitFor('document.querySelector("canvas").height === 800');
    const click = async (x, y) => {
      for (const type of ['mouseMoved', 'mousePressed', 'mouseReleased']) {
        await connection.send('Input.dispatchMouseEvent',
          { type, x, y, button: type === 'mouseMoved' ? 'none' : 'left', clickCount: 1 }, editor.sessionId);
        await sleep(100);
      }
    };
    const press = async (name, code, vk) => {
      for (const type of ['rawKeyDown', 'keyUp']) {
        await connection.send('Input.dispatchKeyEvent',
          { type, key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk }, editor.sessionId);
        await sleep(100);
      }
    };
    await click(800, 600);
    await press('0', 'Digit0', 48);
    await click(260, 24);
    await click(300, 64);
    await click(147, 188);
    await click(147, 103);
    await click(609, 103);
    await editor.screenshot(path.join(shots, 'route-preview.png'));
    check('route: draft is outside the document', (await info(editor)).app.wires === 0);
    await click(609, 260);
    await editor.screenshot(path.join(shots, 'route-committed.png'));
    check('route: clicked endpoints committed one wire', (await info(editor)).app.wires === 1);
    await click(325, 24);
    await click(365, 140);
    await click(455, 205);
    await editor.screenshot(path.join(shots, 'spec-picker.png'));
    await click(450, 411);
    await click(870, 315);
    await editor.screenshot(path.join(shots, 'spec-added.png'));
    await click(840, 369);
    await editor.waitFor(`JSON.parse(Module.ccall('de_web_storage_info','string',[],[])).app.scanCases > 0`,
      { timeoutMs: 20000, description: 'tolerance scan completed' });
    const scanned = (await info(editor)).app;
    check('specs: a manual requirement is checked', scanned.specs === 1 && scanned.scanCases === 1, scanned);
    await editor.screenshot(path.join(shots, 'spec-scanned.png'));
    await press('Escape', 'Escape', 27);
    await editor.screenshot(path.join(shots, 'spec-badge.png'));

    const seedDesign = path.join(REPO, 'docs/contracts/examples/project.v4.json');
    fs.copyFileSync(seedDesign, path.join(site, 'app/seed.dez'));
    const designPage = await openPage();
    await designPage.navigate(`${appUrl}#src=seed.dez`, { waitUntil: 'load' });
    const designInfo = await designPage.waitForAppReady({ timeoutMs: 90000 });
    check(
      'download: a design loaded through the loader opens the editor (not the welcome screen)',
      designInfo.app.startScreen === false && designInfo.app.parts > 0,
      designInfo.app,
    );
    // The browser download events are the authoritative proof that the product
    // asked the page to save; the filesystem copy is Chrome's own side effect.
    const downloadEvents = [];
    const offBegin = connection.on(null, 'Browser.downloadWillBegin', (event) => downloadEvents.push({ kind: 'begin', ...event }));
    const offProgress = connection.on(null, 'Browser.downloadProgress', (event) => downloadEvents.push({ kind: 'progress', ...event }));
    // A real pointer interaction gives the canvas focus before the shortcut.
    await connection.send(
      'Input.dispatchMouseEvent',
      { type: 'mousePressed', x: 640, y: 400, button: 'left', clickCount: 1 },
      designPage.sessionId,
    );
    await connection.send(
      'Input.dispatchMouseEvent',
      { type: 'mouseReleased', x: 640, y: 400, button: 'left', clickCount: 1 },
      designPage.sessionId,
    );
    await new Promise((resolve) => setTimeout(resolve, 300));
    // SDL derives its modifier state from the modifier key's own keydown, not
    // from the `ctrlKey` flag of the letter event, so a real Control press is
    // dispatched first (exactly what a browser sends for Ctrl+S).
    const modifier = process.platform === 'darwin' ? 4 : 2; // CDP: 2 = Control, 4 = Meta
    const key = async (type, name, code, vk, modifiers) => {
      await connection.send(
        'Input.dispatchKeyEvent',
        { type, modifiers, key: name, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk },
        designPage.sessionId,
      );
      await new Promise((resolve) => setTimeout(resolve, 60));
    };
    await key('rawKeyDown', modifier === 4 ? 'Meta' : 'Control', modifier === 4 ? 'MetaLeft' : 'ControlLeft', modifier === 4 ? 91 : 17, modifier);
    await key('rawKeyDown', 's', 'KeyS', 83, modifier);
    await key('keyUp', 's', 'KeyS', 83, modifier);
    await key('keyUp', modifier === 4 ? 'Meta' : 'Control', modifier === 4 ? 'MetaLeft' : 'ControlLeft', modifier === 4 ? 91 : 17, 0);
    let download = await waitForDownload(downloads, 20000);
    if (!download) {
      // One retry: re-focus the canvas with a real click and press Ctrl+S again.
      await connection.send(
        'Input.dispatchMouseEvent',
        { type: 'mousePressed', x: 640, y: 400, button: 'left', clickCount: 1 },
        designPage.sessionId,
      );
      await connection.send(
        'Input.dispatchMouseEvent',
        { type: 'mouseReleased', x: 640, y: 400, button: 'left', clickCount: 1 },
        designPage.sessionId,
      );
      await sleep(200);
      await key('rawKeyDown', modifier === 4 ? 'Meta' : 'Control', modifier === 4 ? 'MetaLeft' : 'ControlLeft', modifier === 4 ? 91 : 17, modifier);
      await key('rawKeyDown', 's', 'KeyS', 83, modifier);
      await key('keyUp', 's', 'KeyS', 83, modifier);
      await key('keyUp', modifier === 4 ? 'Meta' : 'Control', modifier === 4 ? 'MetaLeft' : 'ControlLeft', modifier === 4 ? 91 : 17, 0);
      download = await waitForDownload(downloads, 20000);
    }
    offBegin();
    offProgress();
    const began = downloadEvents.some((event) => event.kind === 'begin');
    const completed = downloadEvents.some((event) => event.kind === 'progress' && event.state === 'completed');
    if (download) {
      check('download: Ctrl+S produced a real .dez download', true, download);
    } else if (began) {
      // Chrome reported the product's download but did not materialise a file in
      // the scratch directory: keep the product proof, flag the browser gap.
      check('download: the product requested a real browser download', true,
            { suggestedFilename: downloadEvents.find((e) => e.kind === 'begin').suggestedFilename, completed });
      check('BLOCKED download: Chrome did not write the downloaded file', false,
            { blocked: true, capabilityGap: 'headless Chromium reported the download event but wrote no file',
              downloads: fs.readdirSync(downloads), completed });
    } else {
      const saveState = await designPage
        .evaluate(`JSON.parse(Module.ccall('de_web_storage_info','string',[],[])).app`)
        .catch(() => null);
      check('download: Ctrl+S produced a real .dez download', false, {
        blocked: true,
        capabilityGap: 'headless Chromium reported neither a download event nor a file for the browser Save path',
        saveState,
        downloads: fs.readdirSync(downloads),
        downloadEvents,
        console: designPage.console.slice(-6),
      });
    }
    if (download) {
      const text = fs.readFileSync(download).toString('utf8');
      let downloaded = null;
      try {
        downloaded = JSON.parse(text);
      } catch (error) {
        downloaded = null;
      }
      check(
        'download: the downloaded file is a project JSON',
        !!downloaded && typeof downloaded.title === 'string' && downloaded.title === designInfo.app.title,
        { title: downloaded && downloaded.title, bytes: text.length, expected: designInfo.app.title },
      );
      fs.copyFileSync(download, path.join(site, 'app/downloaded.dez'));
      const reopenPage = await openPage();
      await reopenPage.navigate(`${appUrl}#src=downloaded.dez`, { waitUntil: 'load' });
      const reopened = await reopenPage.waitForAppReady({ timeoutMs: 90000 });
      check('download: a fresh page reopens the downloaded design through the loader', reopened.app.title === downloaded.title, {
        expected: downloaded.title,
        actual: reopened.app.title,
      });
      check('download: the reopened design has the same parts', reopened.app.parts === downloaded.parts.length, {
        expected: downloaded.parts.length,
        actual: reopened.app.parts,
      });
      await reopenPage.screenshot(path.join(shots, '06-downloaded-reopened.png'));
    } else {
      await designPage.screenshot(path.join(shots, 'fail-download.png'));
    }
  } finally {
    if (connection) connection.close();
    for (const open of pages) {
      try {
        await deadline(open.close(), 5000, 'closing a page');
      } catch (error) {
        /* best effort */
      }
    }
    try {
      await deadline(chrome.close(), 15000, 'closing the browser');
    } catch (error) {
      try {
        chrome.proc.kill('SIGKILL');
      } catch (killError) {
        /* already gone */
      }
    }
    try {
      await deadline(server.close(), 5000, 'closing the test server');
    } catch (error) {
      /* best effort */
    }
    if (process.env.PV_WEB_KEEP) console.log(`scratch kept: ${scratch}`);
    else fs.rmSync(scratch, { recursive: true, force: true });
  }

  environment.durationMs = Date.now() - started;
  finish(results.every((r) => r.ok) ? 0 : 1);
}

async function waitForDownload(directory, timeoutMs) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    const files = fs.readdirSync(directory).filter((name) => !name.endsWith('.crdownload'));
    if (files.length) {
      const file = path.join(directory, files.sort()[0]);
      const stat = fs.statSync(file);
      // wait for the writer to settle
      if (stat.size > 0) {
        await new Promise((resolve) => setTimeout(resolve, 200));
        const settled = fs.statSync(file);
        if (settled.size === stat.size) return file;
      }
    }
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
  return null;
}

main().catch((error) => {
  console.error(`FAIL runner crashed: ${error && error.stack ? error.stack : error}`);
  results.push({ name: 'runner', ok: false, detail: String(error && error.message) });
  try {
    environment.durationMs = Date.now() - started;
    finish(1);
  } catch (e) {
    process.exit(1);
  }
});
