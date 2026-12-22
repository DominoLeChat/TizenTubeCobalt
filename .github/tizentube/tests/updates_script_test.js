// Tests for the updates script
// (third_party/blink/renderer/core/dom/tizentube_updates_script.h): the notice
// on Apple TV, the "Updates" menu, the stable and beta channels, and the
// answer to the TizenTube userscript's own update check.
//
//   node .github/tizentube/tests/updates_script_test.js
//
// Runs the script with small stubs for the browser APIs and a fake clock.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const root = path.join(__dirname, '../../..');
const header = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/tizentube_updates_script.h'), 'utf8');
const updatesJs = header.split('R"JS(')[1].split(')JS"')[0];
const audioJs = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h'), 'utf8')
    .split('R"JS(')[1].split(')JS"')[0];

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
  // Apple TV by default (InstallAppFromURL always answers false there); with
  // opts.android, the commands of TizenTubeUpdater.java.
  const commands = [];
  const resolved = [];
  const app = { instance: { resolveCommand(c) { resolved.push(c); return true; } } };
  class FakeResponse {
    constructor(text, init) { this.text = text; this.status = init.status; this.ok = true; }
    json() { return Promise.resolve(JSON.parse(this.text)); }
  }
  const window = {
    h5vcc: { tizentube: {
      GetVersion: () => opts.version || '2.1.1',
      SetAudioEnhancement() {},
      InstallAppFromURL(command) {
        commands.push(command);
        if (!opts.android) return false;
        const name = command.replace('tizentube-updater:', '');
        if (name === 'ready') return !!opts.downloaded;
        if (name === 'downloading') return !!opts.downloading;
        if (name.startsWith('has:')) return name === 'has:' + opts.downloaded;
        return true;
      },
    } },
    _yttv: { app },
    fetch(url, init) {
      fetches.push({ url, init });
      if (opts.fail) return Promise.reject(new Error('offline'));
      const answer = !opts.releases ? release :
          url.endsWith('/latest') ? opts.releases.find((r) => !r.prerelease) : opts.releases;
      return Promise.resolve({ ok: true, status: 200,
        json: () => Promise.resolve(JSON.parse(JSON.stringify(answer))) });
    },
  };
  const sandbox = {
    window,
    console: { info() {}, warn() {}, log() {} },
    localStorage: new Proxy({
      getItem: (k) => (storage.has(k) ? storage.get(k) : null),
      setItem: (k, v) => storage.set(k, String(v)),
    }, {
      get: (target, k) => target[k] || storage.get(k),
      set: (target, k, v) => { storage.set(k, String(v)); return true; },
    }),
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
    setInterval(fn, ms) {
      const again = () => { fn(); sandbox.setTimeout(again, ms); };
      return sandbox.setTimeout(again, ms);
    },
    Response: FakeResponse, isFinite, Number,
    Date: class extends Date { static now() { return now; } },
    JSON: { parse: JSON.parse, stringify: JSON.stringify }, Promise, Array, String, Math, Object, Error, RegExp,
  };
  sandbox.window.localStorage = sandbox.localStorage;
  vm.createContext(sandbox);
  if (opts.withMenus) vm.runInContext(audioJs, sandbox);
  vm.runInContext(updatesJs, sandbox);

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
    sandbox, window, app, commands, resolved, opts,
    api: window.__ttcUpdates, fetches, nodes, storage, video, advance, flush,
    banner: () => nodes.find((n) => n.id === 'ttc-update-notice'),
    text: () => nodes.map((n) => n.children.map((c) => c.textContent).join(' | ')).join('\n'),
  };
}

const UPSTREAM = 'https://api.github.com/repos/reisxd/TizenTubeCobalt/releases/latest';
const RELEASES = 'https://api.github.com/repos/DominoLeChat/TizenTubeCobalt/releases';

function rel(version, prerelease, assets) {
  return { tag_name: version, prerelease: !!prerelease, draft: false, body: 'notes',
    published_at: '2026-01-01T00:00:00Z',
    assets: (assets || [`TizenTubeCobalt-${version}-arm.apk`, `TizenTubeCobalt-${version}.apk`,
      'TizenTube-Cobalt-tvOS.ipa'])
        .map((name) => ({ name, browser_download_url: `https://x/${version}/${name}` })) };
}

// Sets a value in the configuration like the userscript does.
function choose(env, key, value) {
  const config = JSON.parse(env.storage.get('ytaf-configuration') || '{}');
  config[key] = value;
  env.storage.set('ytaf-configuration', JSON.stringify(config));
}

// What the script asked the interface to show.
const toasts = (env) => env.resolved.filter((c) => c.openPopupAction)
    .map((c) => c.openPopupAction.popup.overlayToastRenderer)
    .map((t) => t.title.simpleText + ' | ' + t.subtitle.simpleText);
const menus = (env) => env.resolved.filter((c) => c.customAction).map((c) => c.customAction.parameters);
const label = (o) => (o.compactLinkRenderer ?
    o.compactLinkRenderer.title.simpleText + ' | ' + o.compactLinkRenderer.subtitle.simpleText :
    `${o.name} [${o.key}=${o.value}]`);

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
  // Betas come before their stable version.
  const order = ['v2.6.6', 'v2.6.7-beta.1', 'v2.6.7-beta.2', 'v2.6.7-beta.10', 'v2.6.7', 'v2.6.8-beta.1'];
  order.forEach((a, i) => order.forEach((b, j) =>
    assert.strictEqual(api._isNewer(a, b.slice(1)), i > j, `${a} > ${b}`)));
  assert.ok(!api._isNewer('v2.6.7-beta.0', '2.6.6'));
  assert.ok(!api._isNewer('v2.6.7-rc.1', '2.6.6'));
});

test('no request during startup, banner after the first check', async () => {
  const env = makeEnv();
  await env.window.fetch(UPSTREAM);  // The userscript asks a few seconds after startup.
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
  assert.strictEqual(JSON.parse(env.storage.get('tizentube.updates')).latest, null);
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
  const reloaded = makeEnv({ storage: Object.fromEntries(env.storage) });
  await reloaded.advance(61 * 1000);
  assert.strictEqual(reloaded.fetches.length, 0, 'rate limited to one query per 30 min');
  assert.ok(!reloaded.banner());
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
// The userscript's own check.
const ask = async (env) => (await env.window.fetch(UPSTREAM)).json();

test('userscript: nothing downloaded yet -> background check, up to date for now', async () => {
  const env = makeEnv({ android: true, version: '2.1.1', releases: [rel('v2.2.0')] });
  const json = await ask(env);
  assert.strictEqual(json.tag_name, 'v2.1.1');
  assert.ok(json.assets.find((a) => a.name.includes('arm64.apk')));
  assert.ok(json.assets.find((a) => a.name.includes('arm.apk')));
  assert.deepStrictEqual(env.commands.slice(-2), ['tizentube-updater:ready', 'tizentube-updater:check']);
  assert.strictEqual(env.fetches.length, 0);
});

test('userscript: update downloaded -> real release, universal APK under both names', async () => {
  const env = makeEnv({ android: true, downloaded: '2.2.0', releases: [rel('v2.2.0')] });
  const json = await ask(env);
  assert.strictEqual(env.fetches[0].url, RELEASES + '/latest');
  assert.strictEqual(json.tag_name, 'v2.2.0');
  for (const n of ['arm64.apk', 'arm.apk']) {
    assert.strictEqual(json.assets.find((a) => a.name.includes(n)).browser_download_url,
        'https://x/v2.2.0/TizenTubeCobalt-v2.2.0.apk');
  }
});

test('userscript: installed beta newer than the stable release is not a downgrade', async () => {
  const env = makeEnv({ android: true, version: '2.7.0', downloaded: '2.7.1', releases: [rel('v2.6.6')] });
  assert.strictEqual((await ask(env)).tag_name, 'v2.7.0');
});

test('userscript: always up to date on Apple TV; other requests are untouched', async () => {
  const env = makeEnv({ releases: [rel('v2.2.0')] });
  assert.strictEqual((await ask(env)).tag_name, 'v2.1.1');
  await env.window.fetch('https://example.com/a');
  assert.strictEqual(env.fetches[0].url, 'https://example.com/a');
});

// ---------------------------------------------------------------------------
// Channels.
const CHANNELS = [rel('cleanup-test1', true), rel('v2.7.0-beta.2', true, ['TizenTubeCobalt-v2.7.0-beta.2.apk']),
  rel('v2.6.6'), rel('v2.7.0-beta.1', true)];

test('stable channel by default: pre-releases are never offered', async () => {
  for (const android of [true, false]) {
    const env = makeEnv({ android, version: '2.6.6', releases: CHANNELS });
    await env.advance(61 * 1000);
    assert.strictEqual(env.fetches[0].url, RELEASES + '/latest');
    assert.ok(!env.banner());
    assert.strictEqual(env.api.state().channel, 'stable');
    assert.ok(env.commands.includes('tizentube-updater:channel:stable'));
  }
});

test('beta channel: highest version this device can install', async () => {
  const storage = { 'ytaf-configuration': '{"ttcUpdateChannel":"beta"}' };
  const tv = makeEnv({ version: '2.6.6', releases: CHANNELS, storage });
  await tv.advance(61 * 1000);
  // 2.7.0-beta.2 has no Apple TV app yet.
  assert.match(tv.text(), /Update available: TizenTube Cobalt 2\.7\.0 beta 1/);
  const android = makeEnv({ android: true, version: '2.6.6', releases: CHANNELS, storage });
  await android.advance(61 * 1000);
  assert.strictEqual(android.api.state().saved.latest.version, '2.7.0-beta.2');
  assert.strictEqual(android.api.state().saved.latest.url, 'https://x/v2.7.0-beta.2/TizenTubeCobalt-v2.7.0-beta.2.apk');
  assert.ok(!android.banner(), 'the banner is for Apple TV');
});

test('changing the channel tells the app, checks at once and says the result', async () => {
  const env = makeEnv({ android: true, version: '2.6.6', releases: CHANNELS });
  await env.advance(61 * 1000);
  choose(env, 'ttcUpdateChannel', 'beta');
  await env.advance(1100);
  assert.ok(env.commands.includes('tizentube-updater:channel:beta'));
  assert.deepStrictEqual(toasts(env), ['Update channel: Beta | Update available: 2.7.0 beta 2']);
  choose(env, 'ttcUpdateChannel', 'stable');
  await env.advance(1100);
  assert.deepStrictEqual(toasts(env).slice(1), ['Update channel: Stable | No update available']);
  assert.strictEqual(env.fetches.length, 3);
});

test('from a beta to the next one, then to the stable version', async () => {
  const storage = { 'ytaf-configuration': '{"ttcUpdateChannel":"beta"}' };
  const releases = [rel('v2.6.7-beta.2', true), rel('v2.6.7-beta.1', true), rel('v2.6.6')];
  let tv = makeEnv({ version: '2.6.7-beta.1', releases, storage });
  await tv.advance(61 * 1000);
  assert.match(tv.text(), /Update available: TizenTube Cobalt 2\.6\.7 beta 2/);
  assert.match(tv.text(), /Installed version: 2\.6\.7 beta 1\./);
  for (const channel of ['beta', 'stable']) {
    tv = makeEnv({ version: '2.6.7-beta.2', releases: [rel('v2.6.7')].concat(releases),
      storage: { 'ytaf-configuration': `{"ttcUpdateChannel":"${channel}"}` } });
    await tv.advance(61 * 1000);
    assert.match(tv.text(), /Update available: TizenTube Cobalt 2\.6\.7 \|/);
  }
});

// ---------------------------------------------------------------------------
// Menus, through the hook of the settings script.
const CHECK = { commandExecutorCommand: { commands: [{ customAction: { action: 'CHECK_FOR_UPDATES' } }] } };
const press = (option) => option.compactLinkRenderer.serviceEndpoint;
const ownMenu = (env) => env.api.settingItem().settingActionRenderer.serviceEndpoint.customAction.parameters;

async function menuEnv(opts) {
  const env = makeEnv(Object.assign({ withMenus: true }, opts));
  await env.advance(600);  // The settings script hooks resolveCommand.
  env.send = async (command) => {
    env.resolved.length = 0;
    env.app.instance.resolveCommand(command);
    for (let i = 0; i < 4; i++) await env.flush();
  };
  return env;
}

test('back to stable with a beta installed: says why nothing is offered', async () => {
  const env = await menuEnv({ version: '2.7.0-beta.1', releases: CHANNELS });
  await env.api.checkNow();
  assert.match(label(ownMenu(env).options[0]), /newer than the channel's latest \(2\.6\.6\)/);
});

test('settings page: version and channel, on both platforms', async () => {
  for (const android of [true, false]) {
    const env = await menuEnv({ android, version: '2.6.6', releases: CHANNELS });
    assert.strictEqual(JSON.parse(env.storage.get('ytaf-configuration')).ttcUpdateChannel, 'stable');
    const page = env.sandbox.JSON.parse(JSON.stringify({ title: { runs: [{ text: 'Settings' }] },
      items: [{ settingCategoryCollectionRenderer: { categoryId: 'x', items: [] } }] }));
    const items = page.items[0].settingCategoryCollectionRenderer.items;
    const entry = items[items.length - 1].settingActionRenderer;
    assert.strictEqual(entry.title.runs[0].text, 'Updates');
    assert.strictEqual(entry.summary.runs[0].text, 'Version 2.6.6 · Channel: Stable');
    const menu = entry.serviceEndpoint.customAction.parameters;
    assert.strictEqual(menu.menuHeader.subtitle, 'Installed version: 2.6.6');
    assert.deepStrictEqual(Array.from(menu.options, label), ['Check for updates | Not checked yet',
      'Stable channel [ttcUpdateChannel=stable]', 'Beta channel [ttcUpdateChannel=beta]']);
  }
});

test('"Check for updates": asks at once even if just checked, opens the menu, installs', async () => {
  const env = await menuEnv({ android: true, version: '2.6.5', downloading: true, releases: CHANNELS });
  await env.advance(61 * 1000);
  const before = env.fetches.length;
  await env.send(CHECK);
  assert.strictEqual(env.fetches.length, before + 1);
  assert.ok(env.commands.includes('tizentube-updater:check-now'));
  assert.strictEqual(menus(env).length, 1);
  assert.strictEqual(label(menus(env)[0].options[0]),
      'Install version 2.6.6 | Downloading in the background');
  assert.strictEqual(toasts(env).length, 0);
  env.opts.downloaded = '2.6.6';
  await env.send(CHECK);
  assert.strictEqual(label(menus(env)[0].options[0]), 'Install version 2.6.6 | Downloaded, ready to install');
  await env.send(press(menus(env)[0].options[0]));
  assert.strictEqual(env.commands[env.commands.length - 1], 'https://x/v2.6.6/TizenTubeCobalt-v2.6.6.apk');
  assert.strictEqual(toasts(env).length, 0);
  env.opts.downloaded = '';
  await env.send(press(ownMenu(env).options[0]));
  assert.match(toasts(env)[0], /^Downloading version 2\.6\.6/);
});

test('"Check for updates": up to date, and GitHub unreachable', async () => {
  const env = await menuEnv({ android: true, version: '2.6.6', releases: CHANNELS });
  await env.send(CHECK);
  assert.deepStrictEqual(toasts(env), ['No update available | Installed version: 2.6.6 · Channel: Stable']);
  assert.strictEqual(menus(env).length, 0);
  env.opts.fail = true;
  await env.send(CHECK);
  assert.match(toasts(env)[0], /^Update check failed/);
});

test('Apple TV: an update is announced, never "installed"', async () => {
  const env = await menuEnv({ version: '2.6.5', releases: CHANNELS });
  await env.send(CHECK);
  const labels = Array.from(menus(env)[0].options, label);
  assert.strictEqual(labels[0], 'Update available: 2.6.6 | To install with ATVLoadly or from a Mac');
  assert.ok(!labels.some((l) => /^Install/.test(l)));
});

test('the channel is also in the userscript\'s updater menu, once', async () => {
  const env = await menuEnv({ version: '2.6.6', releases: CHANNELS });
  const parameters = { options: [{ compactLinkRenderer: { serviceEndpoint: CHECK } },
    { name: 'startup', value: 'enableUpdater' }] };
  await env.send({ customAction: { action: 'OPTIONS_SHOW', parameters } });
  await env.send({ customAction: { action: 'OPTIONS_SHOW', parameters } });
  assert.strictEqual(parameters.options.length, 4);
  const other = { options: [{ name: 'a', value: 'b' }] };
  await env.send({ customAction: { action: 'OPTIONS_SHOW', parameters: other } });
  assert.strictEqual(other.options.length, 1);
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
