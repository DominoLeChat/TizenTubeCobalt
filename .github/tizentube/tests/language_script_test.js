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

function run(opts) {
  opts = opts || {};
  const storage = new Map(Object.entries(opts.storage || {}));
  let cookieJar = opts.cookie || '';
  const written = [];
  let reloads = 0;
  const timers = [];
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
  const document = {
    get cookie() { return cookieJar; },
    set cookie(v) {
      written.push(v);
      const pair = v.split(';')[0];
      cookieJar = cookieJar ? cookieJar + '; ' + pair : pair;
    },
    getElementsByTagName: () => (opts.playing ? [{paused: false, ended: false}] : []),
  };
  const sandbox = {
    window, document, console: {log() {}, warn() {}},
    setTimeout(fn) { timers.push(fn); return timers.length; },
    Date, JSON, Object, String, Math,
  };
  window.window = window;
  vm.createContext(sandbox);
  vm.runInContext(js, sandbox);
  for (let i = 0; i < 200 && timers.length; i++) timers.shift()();
  return {window, written, reloads, storage, state: window.__ttcAutoLanguage &&
      window.__ttcAutoLanguage.state()};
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

const DONE = (extra) => JSON.stringify(Object.assign({done: true}, extra || {}));

test('first launch, English page on a French TV: cookie written and one reload', () => {
  const r = run({lang: 'fr-FR', hl: 'en'});
  assert.strictEqual(r.reloads, 1);
  assert.strictEqual(r.written.length, 1);
  assert.match(r.written[0], /^PREF=hl=fr; expires=/);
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

test('server ignores the cookie: still only one reload ever', () => {
  const first = run({lang: 'fr-FR', hl: 'en'});
  const r = run({lang: 'fr-FR', hl: 'en', cookie: 'PREF=hl=fr',
                 storage: {'tizentube.autolanguage': first.storage.get('tizentube.autolanguage')}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
});

test('after the first launch a language picked by the user is never changed', () => {
  const r = run({lang: 'fr-FR', hl: 'en', cookie: 'PREF=hl=en', storage: {'tizentube.autolanguage': DONE({hl: 'fr'})}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
  assert.strictEqual(r.state.result, 'done-before');
});

test('after the first launch a device language change is not followed', () => {
  const r = run({lang: 'de-DE', hl: 'fr', cookie: 'PREF=hl=fr', storage: {'tizentube.autolanguage': DONE({hl: 'fr'})}});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 0);
});

test('first launch already French from Accept-Language: language pinned, no reload', () => {
  const r = run({lang: 'fr-FR', hl: 'fr'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 1);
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
  const r = run({lang: 'fr-FR', hl: 'en', cookie: 'PREF=f6=40000000&tz=Europe.Paris&hl=en'});
  assert.strictEqual(r.reloads, 1);
});

test('first launch during a video: cookie only, shown at next launch', () => {
  const r = run({lang: 'fr-FR', hl: 'en', playing: true});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 1);
  assert.strictEqual(r.state.result, 'next-launch');
});

test('English TV on an English page: pinned to English, no reload', () => {
  const r = run({lang: 'en-US', hl: 'en'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.written.length, 1);
});

test('unsupported device language changes nothing', () => {
  const r = run({lang: 'tlh', hl: 'en'});
  assert.strictEqual(r.reloads, 0);
  assert.strictEqual(r.state.result, 'unsupported');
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
