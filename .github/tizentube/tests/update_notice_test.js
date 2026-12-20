// Tests for the Apple TV update notice
// (third_party/blink/renderer/core/dom/tizentube_update_notice_script.h) and
// for the release rewrite of the updater glue in document.cc.
//
//   node .github/tizentube/tests/update_notice_test.js
//
// Runs the scripts with small stubs for the browser APIs and a fake clock.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const root = path.join(__dirname, '../../..');
const header = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/tizentube_update_notice_script.h'), 'utf8');
const noticeJs = header.split('R"JS(')[1].split(')JS"')[0];

// ---------------------------------------------------------------------------
// Browser stubs.
function makeEnv(opts) {
  opts = opts || {};
  let now = 1700000000000;
  let timers = [];
  let nextId = 1;
  const storage = new Map(Object.entries(opts.storage || {}));
  const nodes = [];
  const fetches = [];
  const video = { paused: true, ended: false, readyState: 4 };

  function element(tag) {
    return {
      tagName: tag, style: {}, children: [], attributes: {}, textContent: '',
      parentNode: null, id: '',
      setAttribute(k, v) { this.attributes[k] = v; },
      appendChild(c) { c.parentNode = this; this.children.push(c); return c; },
      removeChild(c) {
        this.children.splice(this.children.indexOf(c), 1); c.parentNode = null;
        const i = nodes.indexOf(c); if (i >= 0) nodes.splice(i, 1);
      },
    };
  }
  const body = element('body');
  const origAppend = body.appendChild.bind(body);
  let shown = 0;
  body.appendChild = (c) => { shown++; nodes.push(c); return origAppend(c); };

  const release = opts.release || {
    tag_name: 'v2.2.0',
    assets: [{ name: 'TizenTubeCobalt-v2.2.0.apk' }, { name: 'TizenTube-Cobalt-tvOS.ipa' }],
  };
  const window = {
    h5vcc: { tizentube: { GetVersion: () => opts.version || '2.1.1' } },
    fetch(url, init) {
      fetches.push({ url, init });
      if (opts.fail) return Promise.reject(new Error('offline'));
      return Promise.resolve({ ok: true, status: 200, json: () => Promise.resolve(release) });
    },
  };
  const sandbox = {
    window,
    console: { info() {}, warn() {}, log() {} },
    localStorage: {
      getItem: (k) => (storage.has(k) ? storage.get(k) : null),
      setItem: (k, v) => storage.set(k, String(v)),
    },
    navigator: { language: opts.lang || 'en-US' },
    document: {
      hidden: false,
      body,
      documentElement: { lang: opts.lang || 'en' },
      createElement: element,
      getElementById: (id) => nodes.find((n) => n.id === id) || null,
      querySelectorAll: (sel) => (sel === 'video' && opts.withVideo ? [video] : []),
    },
    setTimeout(fn, ms) { const id = nextId++; timers.push({ id, at: now + ms, fn }); return id; },
    clearTimeout(id) { timers = timers.filter((t) => t.id !== id); },
    Date: class extends Date { static now() { return now; } },
    JSON, Promise, Array, String, Math, Object, Error, RegExp,
  };
  sandbox.window.localStorage = sandbox.localStorage;
  vm.createContext(sandbox);
  vm.runInContext(noticeJs, sandbox);

  async function flush() { for (let i = 0; i < 10; i++) await Promise.resolve(); }
  async function advance(ms) {
    const end = now + ms;
    for (;;) {
      timers.sort((a, b) => a.at - b.at);
      const t = timers[0];
      if (!t || t.at > end) break;
      timers.shift();
      now = t.at;
      t.fn();
      await flush();
    }
    now = end;
    await flush();
  }
  return {
    shownCount: () => shown,
    api: window.__ttcUpdateNotice, fetches, nodes, storage, video, advance, flush,
    banner: () => nodes.find((n) => n.id === 'ttc-update-notice'),
    text: () => nodes.map((n) => n.children.map((c) => c.textContent).join(' | ')).join('\n'),
  };
}

const tests = [];
const test = (name, fn) => tests.push([name, fn]);

// ---------------------------------------------------------------------------
test('version comparison', () => {
  const { api } = makeEnv();
  assert.ok(api._isNewer('v2.2.0', '2.1.1'));
  assert.ok(api._isNewer('2.10.0', '2.9.9'));
  assert.ok(!api._isNewer('v2.1.1', '2.1.1'));
  assert.ok(!api._isNewer('v2.1.0', '2.1.1'));
  assert.ok(!api._isNewer('badge-4k-test1', '2.1.1'));
  assert.ok(!api._isNewer('v2.2.0', ''));
});

test('no request during startup, banner after the first check', async () => {
  const env = makeEnv();
  env.api.check();  // The userscript asks a few seconds after startup.
  await env.advance(30 * 1000);
  assert.strictEqual(env.fetches.length, 0);
  await env.advance(31 * 1000);
  assert.strictEqual(env.fetches.length, 1);
  assert.ok(env.fetches[0].url.endsWith('/repos/DominoLeChat/TizenTubeCobalt/releases/latest'));
  assert.strictEqual(env.fetches[0].init.credentials, 'omit');
  assert.ok(env.banner(), 'banner shown');
  assert.match(env.text(), /Update available: TizenTube Cobalt 2\.2\.0/);
  assert.match(env.text(), /Installed version: 2\.1\.1/);
  assert.match(env.text(), /ATVLoadly/);
  await env.advance(16 * 1000);
  assert.ok(!env.banner(), 'banner hidden after 15 s');
});

test('French text when the interface is in French', async () => {
  const env = makeEnv({ lang: 'fr-FR' });
  await env.advance(61 * 1000);
  assert.match(env.text(), /Mise à jour disponible : TizenTube Cobalt 2\.2\.0/);
  assert.match(env.text(), /Version installée : 2\.1\.1/);
});

test('up to date: nothing shown', async () => {
  const env = makeEnv({ version: '2.2.0' });
  await env.advance(61 * 1000);
  assert.strictEqual(env.fetches.length, 1);
  assert.ok(!env.banner());
});

test('release without the Apple TV app yet: nothing shown', async () => {
  const env = makeEnv({ release: { tag_name: 'v2.2.0', assets: [{ name: 'TizenTubeCobalt-v2.2.0.apk' }] } });
  await env.advance(61 * 1000);
  assert.ok(!env.banner());
  assert.strictEqual(JSON.parse(env.storage.get('tizentube.updatenotice')).latest, null);
});

test('waits while a video plays', async () => {
  const env = makeEnv({ withVideo: true });
  env.video.paused = false;
  await env.advance(61 * 1000);
  assert.ok(!env.banner(), 'not over a playing video');
  await env.advance(5 * 60 * 1000);
  assert.ok(!env.banner());
  env.video.paused = true;
  await env.advance(60 * 1000);
  assert.ok(env.banner(), 'shown once the video stops');
});

test('at most once a day per version, and checks are rate limited', async () => {
  const env = makeEnv();
  await env.advance(61 * 1000);
  assert.ok(env.banner());
  await env.advance(16 * 1000);
  // A later check (the userscript, a new page load) within the day: no banner.
  env.api.check();
  await env.flush();
  assert.strictEqual(env.fetches.length, 1, 'rate limited to one query per 30 min');
  assert.ok(!env.banner());
  await env.advance(6 * 3600 * 1000);
  assert.strictEqual(env.fetches.length, 2);
  assert.ok(!env.banner(), 'not again the same day');
  assert.strictEqual(env.shownCount(), 1);
  await env.advance(24 * 3600 * 1000);
  assert.ok(env.fetches.length >= 3);
  assert.strictEqual(env.shownCount(), 2, 'reminded the next day');
});

test('a new page load remembers what was shown', async () => {
  const first = makeEnv();
  await first.advance(61 * 1000);
  assert.ok(first.banner());
  const second = makeEnv({ storage: Object.fromEntries(first.storage) });
  await second.advance(61 * 1000);
  assert.ok(!second.banner());
});

test('network failure is quiet', async () => {
  const env = makeEnv({ fail: true });
  await env.advance(61 * 1000);
  assert.ok(!env.banner());
  assert.strictEqual(env.fetches.length, 1);
});

// ---------------------------------------------------------------------------
// Updater glue (document.cc): universal APK under the names the userscript
// looks for.
const documentCc = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/document.cc'), 'utf8');
const glueStart = documentCc.indexOf('R"((function() {\n  const from =');
assert.ok(glueStart > 0, 'updater glue found');
const glueSource = documentCc.slice(glueStart);
// The glue is built from C++ string pieces; rebuild it with the repo names.
function glueJs() {
  const pieces = [];
  const re = /R"\(([\s\S]*?)\)"|\+ (kTizenTubeUpstreamRepo|kTizenTubeReleaseRepo) \+/g;
  let m;
  const end = glueSource.indexOf(';\n        ClassicScript::CreateUnspecifiedScript(String::FromUTF8(updater_patch))');
  const src = glueSource.slice(0, end);
  while ((m = re.exec(src))) {
    if (m[1] !== undefined) pieces.push(m[1]);
    else pieces.push(m[2] === 'kTizenTubeUpstreamRepo' ? 'reisxd/TizenTubeCobalt' : 'DominoLeChat/TizenTubeCobalt');
  }
  return pieces.join('');
}

function runGlue(opts) {
  const calls = [];
  const release = opts.release;
  class FakeResponse {
    constructor(body, init) { this.body = body; this.status = (init && init.status) || 200; this.ok = this.status < 300; }
    json() { return Promise.resolve(JSON.parse(this.body)); }
  }
  const window = {
    h5vcc: { tizentube: {
      InstallAppFromURL: (c) => { calls.push(c); return opts.ready === true; },
      GetVersion: () => '2.1.1',
    } },
    fetch: (url) => { calls.push('fetch ' + url); return Promise.resolve(new FakeResponse(JSON.stringify(release))); },
  };
  if (opts.notice) window.__ttcUpdateNotice = { check: () => calls.push('notice.check') };
  const sandbox = { window, Response: FakeResponse, JSON, Promise, Array, Date };
  vm.createContext(sandbox);
  vm.runInContext(glueJs(), sandbox);
  return { window, calls };
}

test('glue: universal APK gets the names the userscript looks for', async () => {
  const release = { tag_name: 'v2.2.0', assets: [
    { name: 'TizenTubeCobalt-v2.2.0.apk', browser_download_url: 'https://x/v2.2.0/TizenTubeCobalt-v2.2.0.apk' },
    { name: 'TizenTube-Cobalt-tvOS.ipa', browser_download_url: 'https://x/ipa' }] };
  const { window, calls } = runGlue({ ready: true, release });
  const res = await window.fetch('https://api.github.com/repos/reisxd/TizenTubeCobalt/releases/latest');
  const json = await res.json();
  assert.ok(calls.includes('fetch https://api.github.com/repos/DominoLeChat/TizenTubeCobalt/releases/latest'));
  const find = (n) => json.assets.find((a) => a.name.includes(n));
  assert.strictEqual(find('arm64.apk').browser_download_url, 'https://x/v2.2.0/TizenTubeCobalt-v2.2.0.apk');
  assert.strictEqual(find('arm.apk').browser_download_url, 'https://x/v2.2.0/TizenTubeCobalt-v2.2.0.apk');
  assert.strictEqual(find('arm64.apk').name, 'TizenTubeCobalt-v2.2.0-arm64.apk');
});

test('glue: legacy copies are kept as they are', async () => {
  const release = { tag_name: 'v2.2.0', assets: [
    { name: 'TizenTubeCobalt-v2.2.0-arm.apk', browser_download_url: 'https://x/arm' },
    { name: 'TizenTubeCobalt-v2.2.0-arm64.apk', browser_download_url: 'https://x/arm64' },
    { name: 'TizenTubeCobalt-v2.2.0.apk', browser_download_url: 'https://x/universal' }] };
  const { window } = runGlue({ ready: true, release });
  const json = await (await window.fetch('https://api.github.com/repos/reisxd/TizenTubeCobalt/releases/latest')).json();
  assert.strictEqual(json.assets.length, 3);
});

test('glue: not downloaded yet -> background check, up to date for now', async () => {
  const { window, calls } = runGlue({ ready: false, release: {} });
  const json = await (await window.fetch('https://api.github.com/repos/reisxd/TizenTubeCobalt/releases/latest')).json();
  assert.strictEqual(json.tag_name, 'v2.1.1');
  assert.deepStrictEqual(calls, ['tizentube-updater:ready', 'tizentube-updater:check']);
});

test('glue: Apple TV -> notice check, userscript always up to date', async () => {
  const { window, calls } = runGlue({ ready: false, notice: true, release: {} });
  const json = await (await window.fetch('https://api.github.com/repos/reisxd/TizenTubeCobalt/releases/latest')).json();
  assert.strictEqual(json.tag_name, 'v2.1.1');
  assert.deepStrictEqual(calls, ['notice.check']);
});

(async () => {
  let failed = 0;
  for (const [name, fn] of tests) {
    try {
      await fn();
      console.log('ok   ' + name);
    } catch (e) {
      failed++;
      console.log('FAIL ' + name + '\n     ' + (e && e.stack || e));
    }
  }
  console.log(failed ? `${failed} test(s) failed` : `all ${tests.length} tests passed`);
  process.exit(failed ? 1 : 0);
})();
