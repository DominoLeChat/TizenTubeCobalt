// Tests for the "Restauration du son compressé" part of the audio settings
// script (third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h).
//
//   node .github/tizentube/tests/audio_restoration_script_test.js
//
// Runs the script with small stubs for the browser APIs and checks the values
// sent to h5vcc.tizentube.SetAudioEnhancement (the order of
// AudioEnhancerSettings::FromValues) and the new submenu.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const header = fs.readFileSync(path.join(__dirname,
    '../../../third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

function run(storedConfig) {
  const intervals = [];
  const sent = [];
  const storage = {};
  if (storedConfig) storage['ytaf-configuration'] = JSON.stringify(storedConfig);
  const resolved = [];
  const app = { instance: { resolveCommand(command) { resolved.push(command); return true; } } };
  const window = {
    localStorage: storage,
    _yttv: { app },
    h5vcc: { tizentube: {
      SetAudioEnhancement(values) { sent.push(Array.from(values)); },
      SetVideoUpscale() {},
      IsVideoUpscaleSupported() { return false; },
    } },
  };
  const context = {
    window, JSON: { parse: JSON.parse, stringify: JSON.stringify },
    console: { info() {}, warn(...a) { throw new Error(a.join(' ')); } },
    setInterval(fn) { intervals.push(fn); }, setTimeout(fn) { fn(); },
    Math, Number, String, Array, Object, isFinite,
  };
  vm.createContext(context);
  vm.runInContext(js, context);
  return { sent, storage, resolved, app,
           tick() { intervals.forEach((fn) => fn()); } };
}

// Fresh install: 29 values, upscaler medium, BBE and Aphex off.
{
  const page = run(null);
  assert.strictEqual(page.sent.length, 1);
  const values = page.sent[0];
  assert.strictEqual(values.length, 29);
  assert.deepStrictEqual(values.slice(26), [2, 0, 0]);
  const config = JSON.parse(page.storage['ytaf-configuration']);
  assert.strictEqual(config.ttcAudioUpscaler, 2);
  assert.strictEqual(config.ttcAudioSonic, 0);
  assert.strictEqual(config.ttcAudioExciter, 0);
}

// Existing configuration without the new keys keeps its settings and gets
// the defaults for the new ones; a later change reaches the engine.
{
  const page = run({ ttcAudioEnabled: true, ttcAudioDefaultsVersion: 3,
                     ttcAudioBassDb: 6, ttcAudioTrebleLevel: 4 });
  const config = JSON.parse(page.storage['ytaf-configuration']);
  assert.strictEqual(config.ttcAudioBassDb, 6);
  assert.strictEqual(config.ttcAudioUpscaler, 2);
  config.ttcAudioUpscaler = 3;
  config.ttcAudioSonic = 1;  // stored by older versions: now ignored
  config.ttcAudioExciter = 2;
  page.storage['ytaf-configuration'] = JSON.stringify(config);
  page.tick();
  const last = page.sent[page.sent.length - 1];
  assert.deepStrictEqual(last.slice(26), [3, 0, 2]);
  assert.strictEqual(last[13], 6);  // bass dB unchanged
}

// The submenu comes right after the presets, with three settings (Sonic was
// removed); the
// treble restoration moved there from "Clarté".
{
  assert.ok(/restorationMenu\(config\),\n\s*equalizerMenu/.test(js));
  const menu = js.split('function restorationMenu')[1].split('function dynamicsMenu')[0];
  for (const key of ['ttcAudioUpscaler', 'ttcAudioTrebleLevel',
                     'ttcAudioExciter']) {
    assert.ok(menu.includes("'" + key + "'"), key);
  }
  assert.ok(!menu.includes('ttcAudioSonic'));
  const clarity = js.split('function clarityMenu')[1].split('function restorationMenu')[0];
  assert.ok(!clarity.includes('ttcAudioTrebleLevel'));
}

console.log('audio_restoration_script_test: OK');
