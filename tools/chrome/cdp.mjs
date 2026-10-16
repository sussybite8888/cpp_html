// Minimal Chrome DevTools Protocol client for the cpp_html reference tools (Node >= 22, no npm dependencies).
// Shared by chrome_ref.mjs and probe_properties.mjs.
//
//   const chrome = await launchChrome({width: 1280, height: 720, dpr: 1});
//   const page = await chrome.newPage();
//   await page.send('Page.enable');
//   ...
//   await chrome.close();            // always call; also runs from process exit handlers
//
// ARCHITECTURE.md section 14.3 lists the launch flags.

import { spawn } from 'node:child_process';
import { mkdirSync, mkdtempSync, readdirSync, rmSync, statSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

export const DEFAULT_CHROME = '/Applications/Google Chrome.app/Contents/MacOS/Google Chrome';
const HERE = dirname(fileURLToPath(import.meta.url));

// One CDP session (browser-level when sessionId is undefined).
export class Session {
  constructor(conn, sessionId) {
    this.conn = conn;
    this.sessionId = sessionId;
    this.listeners = new Map(); // event name -> Set<fn>
  }
  send(method, params = {}, timeoutMs = 60000) {
    return this.conn.call(method, params, this.sessionId, timeoutMs);
  }
  on(event, fn) {
    if (!this.listeners.has(event)) this.listeners.set(event, new Set());
    this.listeners.get(event).add(fn);
    return () => this.listeners.get(event).delete(fn);
  }
  // Resolves with the first event parameters for which `filter` (optional) is truthy.
  waitFor(event, filter = null, timeoutMs = 60000) {
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => { off(); reject(new Error(`timeout waiting for ${event}`)); }, timeoutMs);
      const off = this.on(event, (params) => {
        if (filter && !filter(params)) return;
        clearTimeout(timer);
        off();
        resolve(params);
      });
    });
  }
  emit(event, params) {
    const set = this.listeners.get(event);
    if (set) for (const fn of [...set]) fn(params);
  }
}

class Connection {
  constructor(ws) {
    this.ws = ws;
    this.nextId = 1;
    this.pending = new Map();
    this.sessions = new Map(); // sessionId -> Session
    this.root = new Session(this, undefined);
    this.closed = false;
    ws.addEventListener('message', (ev) => this.onMessage(ev.data));
    ws.addEventListener('close', () => this.onClose());
    ws.addEventListener('error', () => this.onClose());
  }
  onClose() {
    if (this.closed) return;
    this.closed = true;
    for (const { reject, method } of this.pending.values()) reject(new Error(`connection closed during ${method}`));
    this.pending.clear();
  }
  onMessage(data) {
    const msg = JSON.parse(typeof data === 'string' ? data : Buffer.from(data).toString('utf8'));
    if (msg.id !== undefined) {
      const p = this.pending.get(msg.id);
      if (!p) return;
      this.pending.delete(msg.id);
      clearTimeout(p.timer);
      if (msg.error) {
        p.reject(new Error(`${p.method}: ${msg.error.message}${msg.error.data ? ' (' + msg.error.data + ')' : ''}`));
      } else {
        p.resolve(msg.result);
      }
    } else if (msg.method) {
      const s = msg.sessionId ? this.sessions.get(msg.sessionId) : this.root;
      if (s) s.emit(msg.method, msg.params);
    }
  }
  call(method, params, sessionId, timeoutMs) {
    if (this.closed) return Promise.reject(new Error(`connection closed (${method})`));
    const id = this.nextId++;
    const msg = { id, method, params };
    if (sessionId) msg.sessionId = sessionId;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`timeout (${timeoutMs} ms) in ${method}`));
      }, timeoutMs);
      this.pending.set(id, { resolve, reject, method, timer });
      this.ws.send(JSON.stringify(msg));
    });
  }
}

export function chromePath() {
  return process.env.CHROME || DEFAULT_CHROME;
}

// Launches Chrome with the flags of ARCHITECTURE.md section 14.3 and connects to its browser endpoint.
export async function launchChrome({ width = 1280, height = 720, dpr = 1, userAgent = null, extraArgs = [] } = {}) {
  const profileRoot = join(HERE, 'profile'); // gitignored
  mkdirSync(profileRoot, { recursive: true });
  // Profiles of runs that were killed hard are removed after an hour.
  try {
    for (const name of readdirSync(profileRoot)) {
      const dir = join(profileRoot, name);
      if (name.startsWith('p-') && Date.now() - statSync(dir).mtimeMs > 3600e3) rmSync(dir, { recursive: true, force: true });
    }
  } catch {}
  const profile = mkdtempSync(join(profileRoot, 'p-'));
  const args = [
    '--headless=new', '--hide-scrollbars', `--force-device-scale-factor=${dpr}`,
    `--window-size=${width},${height}`, '--disable-lcd-text', '--force-color-profile=srgb',
    '--font-render-hinting=none', '--disable-gpu', '--no-first-run', '--no-default-browser-check',
    '--disable-extensions', '--mute-audio', '--remote-debugging-port=0', `--user-data-dir=${profile}`,
    '--disable-background-networking', '--disable-component-update', '--disable-sync',
    '--disable-features=Translate,MediaRouter', '--allow-file-access-from-files',
    ...(userAgent ? [`--user-agent=${userAgent}`] : []), ...extraArgs, 'about:blank',
  ];
  const proc = spawn(chromePath(), args, { stdio: ['ignore', 'ignore', 'pipe'], detached: false });
  let stderrTail = '';
  let exited = false;
  proc.on('exit', () => { exited = true; });

  const wsUrl = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error('Chrome did not report a DevTools URL within 30 s\n' + stderrTail)), 30000);
    proc.on('error', (e) => { clearTimeout(timer); reject(new Error(`cannot start ${chromePath()}: ${e.message}`)); });
    proc.on('exit', (code) => { clearTimeout(timer); reject(new Error(`Chrome exited early (${code})\n${stderrTail}`)); });
    proc.stderr.on('data', (d) => {
      stderrTail = (stderrTail + d.toString()).slice(-4000);
      const m = /DevTools listening on (ws:\/\/\S+)/.exec(stderrTail);
      if (m) { clearTimeout(timer); resolve(m[1]); }
    });
  }).catch((e) => { cleanup(); throw e; });

  function cleanup() {
    try { if (!exited) proc.kill('SIGKILL'); } catch {}
    try { rmSync(profile, { recursive: true, force: true, maxRetries: 5, retryDelay: 100 }); } catch {}
  }
  const onExit = () => cleanup();
  process.on('exit', onExit);
  for (const sig of ['SIGINT', 'SIGTERM']) process.on(sig, () => { cleanup(); process.exit(130); });

  const ws = new WebSocket(wsUrl);
  await new Promise((resolve, reject) => {
    ws.addEventListener('open', resolve, { once: true });
    ws.addEventListener('error', () => reject(new Error('cannot connect to ' + wsUrl)), { once: true });
  }).catch((e) => { cleanup(); throw e; });
  const conn = new Connection(ws);
  const version = await conn.root.send('Browser.getVersion').catch(() => ({ product: 'Chrome/unknown' }));

  return {
    version: (version.product || '').replace(/^HeadlessChrome\//, '').replace(/^Chrome\//, ''),
    browser: conn.root,
    // Opens a fresh blank tab and returns its flat session.
    async newPage() {
      const { targetId } = await conn.root.send('Target.createTarget', { url: 'about:blank' });
      const { sessionId } = await conn.root.send('Target.attachToTarget', { targetId, flatten: true });
      const session = new Session(conn, sessionId);
      conn.sessions.set(sessionId, session);
      session.targetId = targetId;
      return session;
    },
    async close() {
      try { await conn.root.send('Browser.close', {}, 3000); } catch {}
      try { ws.close(); } catch {}
      await new Promise((r) => { if (exited) r(); else { proc.once('exit', r); setTimeout(r, 2000); } });
      cleanup();
      process.off('exit', onExit);
    },
  };
}
