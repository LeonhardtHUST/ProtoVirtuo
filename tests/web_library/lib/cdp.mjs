// Minimal, dependency-free Chrome DevTools Protocol driver.
//
// The project has no Playwright/Puppeteer dependency and the Web tests must run
// on the machines the project already builds on, so this speaks CDP directly over
// the WebSocket that Node 22+ provides. Everything is created per run: a scratch
// user-data-dir, an ephemeral debugging port and an ephemeral HTTP port.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

export function findChrome() {
  const candidates = [
    process.env.CHROME_PATH,
    'google-chrome',
    'google-chrome-stable',
    'chromium',
    'chromium-browser',
    'chrome',
    '/usr/bin/google-chrome',
    '/usr/bin/google-chrome-stable',
    '/usr/bin/chromium',
    '/usr/bin/chromium-browser',
    '/snap/bin/chromium',
  ];
  for (const candidate of candidates) {
    if (!candidate) continue;
    if (candidate.includes('/')) {
      if (fs.existsSync(candidate)) return candidate;
      continue;
    }
    const which = spawnSync('which', [candidate], { encoding: 'utf8' });
    if (which.status === 0 && which.stdout.trim()) return which.stdout.trim();
  }
  return null;
}

export async function browserVersion(port, timeoutMs = 20000) {
  const deadline = Date.now() + timeoutMs;
  let last = '';
  while (Date.now() < deadline) {
    try {
      const response = await fetch(`http://127.0.0.1:${port}/json/version`);
      if (response.ok) {
        const json = await response.json();
        return json;
      }
      last = `HTTP ${response.status}`;
    } catch (error) {
      last = String(error && error.message);
    }
    await delay(100);
  }
  throw new Error(`the debugging endpoint did not answer: ${last}`);
}

// Launches headless Chrome with an isolated profile. Returns the process, the
// real port (Chrome writes it to DevToolsActivePort for --remote-debugging-port=0)
// and the reported version string for the evidence record.
export async function launchChrome({ userDataDir, executable, extraArgs = [], windowSize = '1280,800' }) {
  const args = [
    '--headless=new',
    '--no-sandbox',
    '--disable-gpu',
    '--disable-dev-shm-usage',
    '--no-first-run',
    '--no-default-browser-check',
    '--disable-extensions',
    '--disable-background-networking',
    '--disable-component-update',
    '--disable-sync',
    '--disable-default-apps',
    '--mute-audio',
    '--hide-scrollbars',
    '--force-device-scale-factor=1',
    '--lang=en-US',
    `--window-size=${windowSize}`,
    `--user-data-dir=${userDataDir}`,
    '--remote-debugging-port=0',
    ...extraArgs,
    'about:blank',
  ];
  const proc = spawn(executable, args, { stdio: ['ignore', 'pipe', 'pipe'] });
  const stdout = [];
  const stderr = [];
  proc.stdout.on('data', (d) => stdout.push(d.toString()));
  proc.stderr.on('data', (d) => stderr.push(d.toString()));
  let exited = null;
  proc.on('exit', (code, signal) => { exited = { code, signal }; });

  const portFile = path.join(userDataDir, 'DevToolsActivePort');
  const deadline = Date.now() + 25000;
  let port = 0;
  while (Date.now() < deadline) {
    if (exited) throw new Error(`Chrome exited before listening (${JSON.stringify(exited)}): ${stderr.join('')}`);
    try {
      const lines = fs.readFileSync(portFile, 'utf8').split('\n');
      port = Number(lines[0]);
      if (port > 0) break;
    } catch (error) {
      /* not written yet */
    }
    await delay(50);
  }
  if (!port) throw new Error(`Chrome did not publish a debugging port: ${stderr.join('')}`);
  return {
    proc,
    port,
    endpoint: `http://127.0.0.1:${port}`,
    logs: { stdout, stderr },
    close() {
      if (exited) return Promise.resolve();
      return new Promise((resolve) => {
        proc.once('exit', () => resolve());
        proc.kill('SIGTERM');
        setTimeout(() => {
          if (!exited) proc.kill('SIGKILL');
          resolve();
        }, 5000);
      });
    },
  };
}

// One WebSocket to the browser target; pages are reached through flatten-mode
// sessions so the whole run shares a single socket.
export class Connection {
  constructor(ws) {
    this.ws = ws;
    this.nextId = 1;
    this.pending = new Map();
    this.listeners = new Map();
  }

  static async open(wsUrl, timeoutMs = 20000) {
    const deadline = Date.now() + timeoutMs;
    let lastError = null;
    while (Date.now() < deadline) {
      try {
        const ws = new WebSocket(wsUrl);
        await new Promise((resolve, reject) => {
          ws.addEventListener('open', resolve, { once: true });
          ws.addEventListener('error', (event) => reject(new Error(`websocket error: ${event.message || 'unknown'}`)), {
            once: true,
          });
        });
        const connection = new Connection(ws);
        connection.connect();
        return connection;
      } catch (error) {
        lastError = error;
        await delay(100);
      }
    }
    throw new Error(`could not open the CDP websocket: ${lastError && lastError.message}`);
  }

  connect() {
    this.ws.addEventListener('message', (event) => {
      let message;
      try {
        message = JSON.parse(typeof event.data === 'string' ? event.data : event.data.toString());
      } catch (error) {
        return;
      }
      if (message.id && this.pending.has(message.id)) {
        const { resolve, reject } = this.pending.get(message.id);
        this.pending.delete(message.id);
        if (message.error) reject(new Error(`${message.error.message} (${message.error.code})`));
        else resolve(message.result);
        return;
      }
      if (message.method) {
        const key = `${message.sessionId || ''}|${message.method}`;
        for (const listener of this.listeners.get(key) || []) listener(message.params);
        for (const listener of this.listeners.get(`|${message.method}`) || []) listener(message.params);
      }
    });
  }

  on(sessionId, method, listener) {
    const key = `${sessionId || ''}|${method}`;
    if (!this.listeners.has(key)) this.listeners.set(key, []);
    this.listeners.get(key).push(listener);
    return () => {
      const list = this.listeners.get(key) || [];
      const at = list.indexOf(listener);
      if (at >= 0) list.splice(at, 1);
    };
  }

  // Every CDP round-trip is bounded: a renderer that stops answering must fail
  // the case with a clear message instead of hanging the whole run.
  send(method, params = {}, sessionId = undefined, timeoutMs = 30000) {
    const id = this.nextId++;
    const message = { id, method, params };
    if (sessionId) message.sessionId = sessionId;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`CDP ${method} did not answer within ${timeoutMs}ms`));
      }, timeoutMs);
      timer.unref?.();
      this.pending.set(id, {
        resolve: (value) => {
          clearTimeout(timer);
          resolve(value);
        },
        reject: (error) => {
          clearTimeout(timer);
          reject(error);
        },
      });
      try {
        this.ws.send(JSON.stringify(message));
      } catch (error) {
        clearTimeout(timer);
        this.pending.delete(id);
        reject(error);
      }
    });
  }

  close() {
    try {
      this.ws.close();
    } catch (error) {
      /* already closed */
    }
  }
}

export class Page {
  constructor(connection, { targetId, sessionId }) {
    this.connection = connection;
    this.targetId = targetId;
    this.sessionId = sessionId;
    this.console = [];
    this.errors = [];
    this.requests = [];
    this._listeners = [];
  }

  static async create(connection, { url = 'about:blank', browserContextId = undefined, initScript = '' } = {}) {
    const params = { url };
    if (browserContextId) params.browserContextId = browserContextId;
    const { targetId } = await connection.send('Target.createTarget', params);
    const page = new Page(connection, { targetId, sessionId: null });
    await page.attach(initScript);
    return page;
  }

  async attach(initScript = '') {
    const { sessionId } = await this.connection.send('Target.attachToTarget', { targetId: this.targetId, flatten: true });
    this.sessionId = sessionId;
    this._listeners.push(
      this.connection.on(sessionId, 'Runtime.consoleAPICalled', (params) => {
        const text = (params.args || [])
          .map((arg) => (arg.value !== undefined ? String(arg.value) : arg.description || arg.type))
          .join(' ');
        this.console.push({ type: params.type, text });
      }),
    );
    this._listeners.push(
      this.connection.on(sessionId, 'Runtime.exceptionThrown', (params) => {
        this.errors.push(params.exceptionDetails && params.exceptionDetails.text ? params.exceptionDetails.text : 'exception');
      }),
    );
    this._listeners.push(
      this.connection.on(sessionId, 'Log.entryAdded', (params) => {
        const entry = params.entry || {};
        if (entry.level === 'error' || entry.level === 'warning') {
          this.console.push({ type: `log-${entry.level}`, text: entry.text || '' });
        }
      }),
    );
    await this.connection.send('Runtime.enable', {}, sessionId);
    await this.connection.send('Log.enable', {}, sessionId);
    await this.connection.send('Page.enable', {}, sessionId);
    if (initScript) await this.connection.send('Page.addScriptToEvaluateOnNewDocument', { source: initScript }, sessionId);
    return this;
  }

  async evaluate(expression, { awaitPromise = true, timeoutMs = 30000 } = {}) {
    const result = await this.connection.send(
      'Runtime.evaluate',
      {
        expression,
        awaitPromise,
        returnByValue: true,
        userGesture: true,
        timeout: timeoutMs,
      },
      this.sessionId,
    );
    if (result.exceptionDetails) {
      const detail = result.exceptionDetails;
      const text = detail.exception ? detail.exception.description || detail.exception.value : detail.text;
      throw new Error(`evaluate failed: ${text}`);
    }
    return result.result ? result.result.value : undefined;
  }

  async navigate(url, { waitUntil = 'domcontentloaded', timeoutMs = 30000 } = {}) {
    const loaded = new Promise((resolve) => {
      const off = this.connection.on(this.sessionId, 'Page.loadEventFired', () => {
        off();
        resolve();
      });
      setTimeout(() => {
        off();
        resolve();
      }, timeoutMs);
    });
    await this.connection.send('Page.navigate', { url }, this.sessionId);
    if (waitUntil === 'load') await loaded;
    return this;
  }

  async reload({ timeoutMs = 30000 } = {}) {
    const loaded = new Promise((resolve) => {
      const off = this.connection.on(this.sessionId, 'Page.loadEventFired', () => {
        off();
        resolve();
      });
      setTimeout(() => {
        off();
        resolve();
      }, timeoutMs);
    });
    await this.connection.send('Page.reload', { ignoreCache: false }, this.sessionId);
    await loaded;
    return this;
  }

  async waitFor(expression, { timeoutMs = 20000, intervalMs = 100, description = expression } = {}) {
    const deadline = Date.now() + timeoutMs;
    let last;
    while (Date.now() < deadline) {
      try {
        last = await this.evaluate(expression, { timeoutMs: 15000 });
        if (last) return last;
      } catch (error) {
        last = `error: ${error.message}`;
      }
      await delay(intervalMs);
    }
    throw new Error(`timed out waiting for ${description}; last value: ${JSON.stringify(last)}`);
  }

  // Waits for the app AND its durable store: the loader populates the store
  // before main(), so this is also the proof that ordering held.
  async waitForAppReady({ timeoutMs = 60000 } = {}) {
    return this.waitFor(
      `(() => {
         if (typeof Module === 'undefined' || !Module || !Module.pvStore) return false;
         if (!Module.ccall) return false;
         const raw = Module.ccall('de_web_storage_info', 'string', [], []);
         if (!raw) return false;
         const info = JSON.parse(raw);
         return info.app && info.app.present && info.app.startupCompleted ? info : false;
       })()`,
      { timeoutMs, description: 'the web app and its storage report ready' },
    );
  }

  async call(exported, returnType, args = []) {
    return this.evaluate(
      `Module.ccall(${JSON.stringify(exported)}, ${JSON.stringify(returnType)}, ${JSON.stringify(
        args.map((_, i) => typeof args[i] === 'number' ? 'number' : 'string'),
      )}, ${JSON.stringify(args)})`,
    );
  }

  async screenshot(file) {
    const { data } = await this.connection.send('Page.captureScreenshot', { format: 'png' }, this.sessionId);
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, Buffer.from(data, 'base64'));
    return file;
  }

  async close() {
    for (const off of this._listeners) off();
    try {
      await this.connection.send('Target.closeTarget', { targetId: this.targetId }, undefined, 5000);
    } catch (error) {
      /* the target may already be gone or wedged */
    }
  }
}
