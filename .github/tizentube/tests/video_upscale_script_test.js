// Tests for the "Upscale vidéo" part of the audio settings script
// (third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h).
//
//   node .github/tizentube/tests/video_upscale_script_test.js
//
// Runs the script with small stubs for the browser APIs, as on Apple TV and
// on Android TV, and checks what reaches h5vcc.tizentube.SetVideoUpscale and
// what is added to the settings page and the player's settings panel.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const header = fs.readFileSync(path.join(__dirname,
    '../../../third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

function run(supported, storedConfig) {
  const intervals = [];
  const calls = [];
  const storage = {};
  if (storedConfig) storage['ytaf-configuration'] = JSON.stringify(storedConfig);
  const resolved = [];
  const app = { instance: { resolveCommand(command) { resolved.push(command); return true; } } };
  const window = {
    localStorage: storage,
    _yttv: { app },
    h5vcc: { tizentube: {
      SetAudioEnhancement() {},
      SetVideoUpscale(enabled) { calls.push(enabled); },
      IsVideoUpscaleSupported() { return supported; },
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
  return {
    calls, storage, resolved, app,
    tick() { intervals.forEach((fn) => fn()); },
    parse(text) { return context.JSON.parse(text); },
  };
}

function settingsPage() {
  return JSON.stringify({ title: { runs: [{ text: 'Paramètres' }] }, items: [
    { settingCategoryCollectionRenderer: { categoryId: 'x', items: [] } }] });
}

function playerPopup() {
  const list = { items: [
    { compactLinkRenderer: { title: { simpleText: 'Qualité' } } },
    { compactLinkRenderer: { title: { simpleText: 'Vitesse' } } }] };
  const panel = { overlayPanelRenderer: { content: { overlayPanelItemListRenderer: list } } };
  return { openPopupAction: { uniqueId: 'playback-settings', popup: {
    overlaySectionRenderer: { overlay: { overlayTwoPanelRenderer: { actionPanel: panel } } } } } };
}

function popupItems(command) {
  return command.openPopupAction.popup.overlaySectionRenderer.overlay
      .overlayTwoPanelRenderer.actionPanel.overlayPanelRenderer.content
      .overlayPanelItemListRenderer.items;
}

function findUpscaleSetting(page) {
  const category = page.items.find((i) => i.settingCategoryCollectionRenderer &&
      i.settingCategoryCollectionRenderer.categoryId === 'tizentube_audio_category');
  assert.ok(category, 'audio category added');
  return category.settingCategoryCollectionRenderer.items.find((i) =>
      i.settingActionRenderer && i.settingActionRenderer.itemId === 'tizentube_upscale_open_action');
}

// Apple TV, first launch: off by default, sent at startup, stored.
{
  const t = run(true);
  assert.deepStrictEqual(t.calls, [false]);
  assert.strictEqual(JSON.parse(t.storage['ytaf-configuration']).ttcVideoUpscale, false);

  // Switched on in the menu (the userscript stores it): picked up by the poll.
  const config = JSON.parse(t.storage['ytaf-configuration']);
  config.ttcVideoUpscale = true;
  t.storage['ytaf-configuration'] = JSON.stringify(config);
  t.tick();
  assert.deepStrictEqual(t.calls, [false, true]);
  t.tick();
  assert.deepStrictEqual(t.calls, [false, true], 'sent once per change');

  // Settings page: a switch.
  const item = findUpscaleSetting(t.parse(settingsPage()));
  assert.ok(item, 'upscale entry on the settings page');
  assert.match(item.settingActionRenderer.summary.runs[0].text, /Activé$/);
  const options = item.settingActionRenderer.serviceEndpoint.customAction.parameters.options;
  assert.strictEqual(options[0].value, 'ttcVideoUpscale');

  // Player panel: shortcut after the audio one, refreshed rather than duplicated.
  t.tick();  // Installs the resolveCommand hook.
  const popup = playerPopup();
  t.app.instance.resolveCommand(popup);
  let items = popupItems(popup);
  const titles = items.map((i) => i.compactLinkRenderer.title.simpleText);
  assert.deepStrictEqual(titles, ['Qualité', 'Vitesse', 'Amélioration du son', 'Upscale vidéo']);
  config.ttcVideoUpscale = false;
  t.storage['ytaf-configuration'] = JSON.stringify(config);
  t.app.instance.resolveCommand(popup);
  items = popupItems(popup);
  assert.strictEqual(items.length, 4);
  assert.strictEqual(items[3].compactLinkRenderer.subtitle.simpleText, 'Désactivé');
}

// A configuration saved with the switch on is applied at startup.
{
  const t = run(true, { ttcAudioDefaultsVersion: 3, ttcVideoUpscale: true });
  assert.deepStrictEqual(t.calls, [true]);
}

// Android TV: no switch, an explanation instead, nothing in the player panel.
{
  const t = run(false);
  const item = findUpscaleSetting(t.parse(settingsPage()));
  assert.ok(item);
  const options = item.settingActionRenderer.serviceEndpoint.customAction.parameters.options;
  assert.ok(options.every((o) => o.compactLinkRenderer), 'information only');
  assert.match(JSON.stringify(options), /SHIELD/);
  t.tick();
  const popup = playerPopup();
  t.app.instance.resolveCommand(popup);
  const titles = popupItems(popup).map((i) => i.compactLinkRenderer.title.simpleText);
  assert.ok(!titles.includes('Upscale vidéo'));
}

console.log('video_upscale_script_test: OK');
