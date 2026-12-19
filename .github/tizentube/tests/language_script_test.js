// Tests for the automatic interface language
// (third_party/blink/renderer/core/dom/tizentube_language_script.h).
//
//   node .github/tizentube/tests/language_script_test.js
//
// Runs the script with small stubs for the browser APIs and fake timers.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const root = path.join(__dirname, '../../..');
const header = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/tizentube_language_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

// Tiny cookie jar: one cookie per (name, domain-wide or host-only), listed
// oldest first like Chromium does for cookies with the same path.
function makeJar(initial) {
  const list = [];
  let seq = 0;
  function set(str) {
    const parts = str.split(';').map((x) => x.trim());
    const eq = parts[0].indexOf('=');
    const name = parts[0].substring(0, eq);
    const value = parts[0].substring(eq + 1);
    const domainWide = parts.some((x) => /^domain=/i.test(x));
    const i = list.findIndex((c) => c.name === name && c.domainWide === domainWide);
    if (i >= 0) list[i].value = value;
    else list.push({name, value, domainWide, seq: seq++});
  }
  (initial || []).forEach(set);
  return {
    set,
    get: () => list.slice().sort((x, y) => x.seq - y.seq).map((c) => c.name + '=' + c.value).join('; '),
    list,
  };
}

function run(opts) {
  opts = opts || {};
  const storage = new Map(Object.entries(opts.storage || {}));
  const jar = opts.jar || makeJar(opts.cookie ? [].concat(opts.cookie) : []);
  const written = [];
  let reloads = 0;
  const timers = [];
  class Document {}
  Object.defineProperty(Document.prototype, 'cookie', {
    configurable: true,
    get() { return jar.get(); },
    set(v) { written.push(v); jar.set(v); },
  });
  const document = new Document();
  document.getElementsByTagName = () => (opts.playing ? [{paused: false, ended: false}] : []);
  const window = {
    location: {
      hostname: opts.host || 'www.youtube.com',
      reload() { reloads++; },
    },
    navigator: {language: opts.lang || 'fr-FR', languages: opts.languages},
    localStorage: {
      getItem: (k) => (storage.has(k) ? storage.get(k) : null),
      setItem: (k, v) => storage.set(k, String(v)),
    },
    yt: opts.noConfig ? undefined : {config_: {HL: opts.hl || 'en'}},
  };
  const sandbox = {
    window, document, Document, console: {log() {}, warn() {}},
    setTimeout(fn) { timers.push(fn); return timers.length; },
    Date, JSON, Object, String, Math,
  };
  window.window = window;
  vm.createContext(sandbox);
  vm.runInContext(js, sandbox);
  const result = {window, document, written, jar, storage,
    get reloads() { return reloads; },
    get state() { return window.__ttcAutoLanguage && window.__ttcAutoLanguage.state(); },
    drain() { for (let i = 0; i < 200 && timers.length; i++) timers.shift()(); },
  };
  if (!opts.noDrain) result.drain();
  return result;
}

let passed = 0;
function test(name, fn) {
  fn();
  passed++;
  console.log('ok -', name);
}

test('maps device tags to YouTube hl codes', () => {
  const m = run({hl: 'fr'}).window.__ttcAutoLanguage.toYoutubeHl;
  const cases = {
    'fr-FR': 'fr', 'fr': 'fr', 'fr_CA': 'fr-CA', 'en-US': 'en', 'en-GB': 'en-GB',
    'en-AU': 'en-GB', 'pt-BR': 'pt', 'pt-PT': 'pt-PT', 'es-ES': 'es', 'es-MX': 'es-419',
    'es-US': 'es-US', 'zh-Hans-CN': 'zh-CN', 'zh-Hant-TW': 'zh-TW', 'zh-HK': 'zh-HK',
    'zh-Hant-HK': 'zh-HK', 'he-IL': 'iw', 'nb-NO': 'no', 'sr-Latn-RS': 'sr-Latn',
    'de-CH': 'de', 'ja-JP': 'ja', 'xx-YY': null, '': null,
  };
  for (const [tag, hl] of Object.entries(cases)) {
    assert.strictEqual(m(tag), hl, tag);
  }
});

const DONE = (extra) => JSON.stringify(Object.assign({done: true, reset: 'v2.5'}, extra || {}));
const DONE_OLD = (extra) => JSON.stringify(Object.assign({done: true}, extra || {}));

test('first launch, English page on a French TV: cookie written and one reload', () => {
  const r = run({lang: 'fr-FR', hl: 'en'});
  assert.strictEqual(r.reloads, 1);
  assert.strictEqual(r.written.length, 2);
  assert.match(r.written[0], /^PREF=hl=fr; expires=.*; path=\/; domain=\.youtube\.com$/);
  assert.match(r.written[1], /^PREF=hl=fr; expires=.*; path=\/$/);
  assert.strictEqual(r.state.result, 'reload');
  const saved = JSON.parse(r.storage.get('tizentube.autolanguage'));
  assert.strictEqual(saved.done, true);
  assert.strictEqual(saved.hl, 'fr');
});

test('second launch (page now French): nothing happens', () => {
  const first = run({lang: 'fr-FR', hl: 'en'});
  const r = run({lang: 'fr-FR', hl: 'fr', cookie: 'PREF=hl=fr',
                 storage: {'tizentube.autolanguage': first.storage.get('tizentube.autolanguage')}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
  assert.strictEqual(r.state.result, 'done-before');
});

test('cookie lost or ignored after the first launch: language put back, once per 10 min', () => {
  const first = run({lang: 'fr-FR', hl: 'en'});
  const stored = first.storage.get('tizentube.autolanguage');
  const r = run({lang: 'fr-FR', hl: 'en', storage: {'tizentube.autolanguage': stored}});
  assert.strictEqual(r.reloads, 1);
  assert.strictEqual(r.state.result, 'restore');
  assert.ok(r.jar.list.every((c) => c.value === 'hl=fr'));
  const again = run({lang: 'fr-FR', hl: 'en', storage: {'tizentube.autolanguage': r.storage.get('tizentube.autolanguage')}});
  assert.strictEqual(again.reloads, 0);
  assert.strictEqual(again.state.result, 'restore-failed');
});

test('language picked in the settings is put back after a restart that lost it', () => {
  const r = run({lang: 'en-US', hl: 'en', storage: {'tizentube.autolanguage': DONE({hl: 'en', user: 'fr'})}});
  assert.strictEqual(r.reloads, 1);
  assert.ok(r.jar.list.every((c) => c.value === 'hl=fr'));
});

test('after the first launch a language picked by the user is never changed', () => {
  const r = run({lang: 'fr-FR', hl: 'en', cookie: 'PREF=hl=en', storage: {'tizentube.autolanguage': DONE({hl: 'fr'})}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
  assert.strictEqual(r.state.result, 'done-before');
  assert.strictEqual(JSON.parse(r.storage.get('tizentube.autolanguage')).user, 'en');
});

test('after the first launch a device language change is not followed', () => {
  const r = run({lang: 'de-DE', hl: 'fr', cookie: 'PREF=hl=fr', storage: {'tizentube.autolanguage': DONE({hl: 'fr'})}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
});

test('first launch already French from Accept-Language: language pinned, no reload', () => {
  const r = run({lang: 'fr-FR', hl: 'fr'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 2);
  assert.match(r.written[0], /^PREF=hl=fr;/);
  assert.strictEqual(JSON.parse(r.storage.get('tizentube.autolanguage')).done, true);
});

test('first launch with a language already picked by hand: kept', () => {
  const r = run({lang: 'fr-FR', hl: 'en', cookie: 'PREF=hl=en'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
  assert.strictEqual(r.state.result, 'user-choice');
  assert.strictEqual(JSON.parse(r.storage.get('tizentube.autolanguage')).done, true);
});

test('server PREF cookie with other fields is not a user choice', () => {
  const r = run({lang: 'fr-FR', hl: 'en', cookie: 'PREF=f6=40000000&tz=Europe.Paris&hl=en; domain=.youtube.com'});
  assert.strictEqual(r.reloads, 1);
  // The server cookie keeps its fields and gets the new hl.
  assert.strictEqual(r.jar.list.find((c) => c.domainWide).value, 'f6=40000000&tz=Europe.Paris&hl=fr');
});

test('settings menu pick with an older server PREF cookie: hl lands in both cookies', () => {
  // The bug seen on Apple TV: the server cookie is sent first and YouTube
  // reads only that one, so "PREF=hl=fr" alone was ignored after the reload.
  const r = run({lang: 'en-US', hl: 'en', storage: {'tizentube.autolanguage': DONE()},
                 cookie: 'PREF=f6=40000000&tz=Europe.Paris; domain=.youtube.com'});
  r.document.cookie = 'PREF=hl=fr; expires=Fri, 01 Jan 2036 00:00:00 GMT;';
  const first = r.jar.get().split('; ')[0];
  assert.strictEqual(first, 'PREF=f6=40000000&tz=Europe.Paris&hl=fr');
  assert.ok(r.jar.list.every((c) => /(^|&)hl=fr$/.test(c.value)));
  const saved = JSON.parse(r.storage.get('tizentube.autolanguage'));
  assert.strictEqual(saved.user, 'fr');
});

test('settings menu pick before the first-launch check: the pick wins', () => {
  const r = run({lang: 'de-DE', hl: 'en', noDrain: true});
  r.document.cookie = 'PREF=hl=fr; expires=Fri, 01 Jan 2036 00:00:00 GMT;';
  r.drain();
  assert.strictEqual(r.reloads, 0);
  assert.ok(r.jar.list.every((c) => c.value === 'hl=fr'));
});

test('other cookies and YouTube PREF writes go through untouched', () => {
  const r = run({lang: 'fr-FR', hl: 'fr', storage: {'tizentube.autolanguage': DONE()}});
  r.document.cookie = 'VISITOR_INFO1_LIVE=abc; path=/';
  r.document.cookie = 'PREF=f6=1&hl=en; path=/; domain=.youtube.com';
  assert.deepStrictEqual(r.written, ['VISITOR_INFO1_LIVE=abc; path=/', 'PREF=f6=1&hl=en; path=/; domain=.youtube.com']);
});

test('first launch during a video: cookie only, shown at next launch', () => {
  const r = run({lang: 'fr-FR', hl: 'en', playing: true});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 2);
  assert.strictEqual(r.state.result, 'next-launch');
});

test('English TV on an English page: pinned to English, no reload', () => {
  const r = run({lang: 'en-US', hl: 'en'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 2);
});

test('unsupported device language changes nothing', () => {
  const r = run({lang: 'tlh', hl: 'en'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.state.result, 'unsupported');
});

test('update to 2.5: device language set once, over an older pick', () => {
  const r = run({lang: 'fr-FR', hl: 'en', cookie: ['PREF=hl=en', 'PREF=f6=4&tz=Europe.Paris&hl=en; domain=.youtube.com'],
                 storage: {'tizentube.autolanguage': DONE_OLD({user: 'en'})}});
  assert.strictEqual(r.reloads, 1);
  assert.strictEqual(r.state.reset, 'v2.5');
  assert.ok(r.jar.list.every((c) => /(^|&)hl=fr(&|$)/.test(c.value)));
  const saved = JSON.parse(r.storage.get('tizentube.autolanguage'));
  assert.strictEqual(saved.reset, 'v2.5');
  assert.strictEqual(saved.user, undefined);
  // Next launch: the user picks English again, and it stays.
  const next = run({lang: 'fr-FR', hl: 'fr', jar: r.jar, storage: {'tizentube.autolanguage': r.storage.get('tizentube.autolanguage')}, noDrain: true});
  next.document.cookie = 'PREF=hl=en; expires=Fri, 01 Jan 2036 00:00:00 GMT;';
  const after = run({lang: 'fr-FR', hl: 'en', jar: next.jar, storage: {'tizentube.autolanguage': next.storage.get('tizentube.autolanguage')}});
  assert.strictEqual(after.reloads, 0);
  assert.strictEqual(after.state.result, 'done-before');
});

test('update to 2.5 on a TV already in the right language: no reload', () => {
  const r = run({lang: 'fr-FR', hl: 'fr', cookie: 'PREF=hl=fr', storage: {'tizentube.autolanguage': DONE_OLD({hl: 'fr'})}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(JSON.parse(r.storage.get('tizentube.autolanguage')).reset, 'v2.5');
});

test('other sites are left alone', () => {
  const r = run({host: 'accounts.google.com', hl: 'en'});
  assert.strictEqual(r.window.__ttcAutoLanguage, undefined);
  assert.strictEqual(r.reloads, 0);
});

test('page without yt.config_: gives up quietly', () => {
  const r = run({noConfig: true});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.state.result, 'no-page-language');
});

console.log(`\n${passed} tests passed`);
