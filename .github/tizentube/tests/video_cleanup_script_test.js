// Tests for the "Picture cleanup" part of the settings script
// (third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h):
// the level sent to h5vcc.tizentube.SetVideoCleanup, its menu in the player's
// settings panel (it has no entry in the settings page, where only the home
// screen recommendations of Android TV are added), on Apple TV and Android TV (not on builds before 2.6
// on Android TV, which can't clean the picture); labels in English, or in French when
// YouTube's interface is in French.
//
//   node .github/tizentube/tests/video_cleanup_script_test.js
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const header = fs.readFileSync(path.join(__dirname,
    '../../../third_party/blink/renderer/core/dom/tizentube_audio_settings_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

// |platform|: 'tvos', 'android', or 'android-old' (a build before 2.6,
// without IsVideoCleanupSupported()).
function run(storedConfig, platform, hl) {
  const appleTv = platform === 'tvos';
  const intervals = [];
  const cleanup = [];
  const storage = {};
  if (storedConfig) storage['ytaf-configuration'] = JSON.stringify(storedConfig);
  const resolved = [];
  const app = { instance: { resolveCommand(command) { resolved.push(command); return true; } } };
  const bridge = {
    SetAudioEnhancement() {},
    SetVideoUpscale() {},
    IsVideoUpscaleSupported() { return appleTv; },
    SetVideoCleanup(level) { cleanup.push(level); },
  };
  if (platform !== 'android-old') {
    bridge.IsVideoCleanupSupported = () => true;
  }
  const window = {
    yt: hl ? { config_: { HL: hl } } : undefined,
    localStorage: storage,
    _yttv: { app },
    h5vcc: { tizentube: bridge },
    navigator: { userAgent: appleTv ?
        'Mozilla/5.0 (iPhone; CPU OS 26_2 like Mac OS X) Cobalt/27' :
        'Mozilla/5.0 (Linux aarch64; Android 14) Cobalt/27' },
  };
  const context = {
    window, JSON: { parse: JSON.parse, stringify: JSON.stringify },
    console: { info() {}, warn(...a) { throw new Error(a.join(' ')); } },
    setInterval(fn) { intervals.push(fn); }, setTimeout(fn) { fn(); },
    Math, Number, String, Array, Object, isFinite,
  };
  vm.createContext(context);
  vm.runInContext(js, context);
  return { cleanup, storage, app, context,
           tick() { intervals.forEach((fn) => fn()); } };
}

function settingsPage(page) {
  const response = page.context.JSON.parse(JSON.stringify({
    title: { runs: [{ text: 'Settings' }] },
    items: [{ settingCategoryCollectionRenderer: { categoryId: 'x', items: [] } }],
  }));
  return response.items;
}

function playerPopup(page) {
  page.tick();  // hooks resolveCommand
  const list = { items: [{ a: 1 }, { b: 2 }, { c: 3 }] };
  page.app.instance.resolveCommand({ openPopupAction: {
    uniqueId: 'playback-settings',
    popup: { overlaySectionRenderer: { overlay: { overlayTwoPanelRenderer: {
      actionPanel: { overlayPanelRenderer: { content: {
        overlayPanelItemListRenderer: list } } } } } } } } });
  return list.items;
}

function title(item) {
  return item.settingActionRenderer ?
      item.settingActionRenderer.title.runs[0].text :
      item.compactLinkRenderer && item.compactLinkRenderer.title.simpleText;
}

// Apple TV, fresh install: off (since 2.6.5), sent at start; a change is
// sent once.
{
  const page = run(null, 'tvos');
  assert.deepStrictEqual(page.cleanup, [0]);
  const config = JSON.parse(page.storage['ytaf-configuration']);
  assert.strictEqual(config.ttcVideoCleanup, 0);
  config.ttcVideoCleanup = '3';  // the userscript may store strings
  page.storage['ytaf-configuration'] = JSON.stringify(config);
  page.tick();
  page.tick();
  assert.deepStrictEqual(page.cleanup, [0, 3]);
  config.ttcVideoCleanup = 0;
  page.storage['ytaf-configuration'] = JSON.stringify(config);
  page.tick();
  assert.deepStrictEqual(page.cleanup, [0, 3, 0]);
}

// An existing configuration keeps its other settings and gets the level.
{
  const page = run({ ttcAudioEnabled: true, ttcAudioDefaultsVersion: 4,
                     ttcAudioBassDb: 6 }, 'tvos');
  const config = JSON.parse(page.storage['ytaf-configuration']);
  assert.strictEqual(config.ttcAudioBassDb, 6);
  assert.strictEqual(config.ttcVideoCleanup, 0);
}

// Settings page: only the home screen recommendations, where the launcher
// script runs (Android TV).
{
  for (const platform of ['tvos', 'android']) {
    const page = run(null, platform);
    assert.strictEqual(settingsPage(page).length, 1, 'nothing added');
  }
  const page = run(null, 'android');
  page.context.window.__ttcLauncher = {};
  const items = settingsPage(page);
  assert.strictEqual(items.length, 2);
  assert.deepStrictEqual(Array.from(
      items[0].settingCategoryCollectionRenderer.items, title),
      ['Home screen recommendations']);
}

// Player popup: the entry, with its 4 levels, in English
// by default and in French when YouTube is in French.
for (const [hl, cleanupTitle, audioTitle, light] of [
    [undefined, 'Picture cleanup', 'Sound enhancement', 'Light'],
    ['en-GB', 'Picture cleanup', 'Sound enhancement', 'Light'],
    ['fr', "Nettoyage de l'image", 'Amélioration du son', 'Léger']]) {
  const page = run({ ttcAudioDefaultsVersion: 4, ttcVideoCleanup: 1,
                     ttcVideoCleanupOffReset: true },
                   hl === 'fr' ? 'android' : 'tvos', hl);
  const items = playerPopup(page);
  const audio = items.findIndex((i) => title(i) === audioTitle);
  const video = items.findIndex((i) => title(i) === cleanupTitle);
  assert.ok(audio >= 0 && video === audio + 1, 'shortcut after the audio one');
  const entry = items[video].compactLinkRenderer;
  assert.strictEqual(entry.subtitle.simpleText, light);
  const menu = entry.serviceEndpoint.commandExecutorCommand.commands[0].customAction;
  assert.strictEqual(menu.action, 'OPTIONS_SHOW');
  assert.strictEqual(menu.parameters.selectedIndex, 1);
  assert.strictEqual(menu.parameters.menuHeader, cleanupTitle);
  assert.strictEqual(menu.parameters.options[1].name, light);
  assert.strictEqual(JSON.stringify(menu.parameters.options.map((o) => o.value)), "[0,1,2,3]");
  assert.ok(menu.parameters.options.every((o) => o.key === 'ttcVideoCleanup'));

  // Shown again: refreshed, not duplicated.
  const again = playerPopup(page);
  assert.strictEqual(again.filter((i) => title(i) === cleanupTitle).length, 1);
}

// Android TV 2.6 and later: the level is sent (off by default since 2.6.5).
{
  const page = run(null, 'android');
  assert.deepStrictEqual(page.cleanup, [0]);
}

// Android TV before 2.6: nothing sent, no menu.
{
  const page = run(null, 'android-old');
  assert.deepStrictEqual(page.cleanup, []);
  assert.ok(!playerPopup(page).some((i) => title(i) === 'Picture cleanup'));
}

console.log('video_cleanup_script_test: OK');

// 2.6.5: off by default, and turned off once for everyone who had it on,
// on Android TV and Apple TV; a later choice is kept.
{
  const fresh = run(null, 'android');
  assert.deepStrictEqual(fresh.cleanup, [0]);
  const updated = run({ttcVideoCleanup: 2, ttcAudioDefaultsVersion: 4},
                      'android');
  assert.deepStrictEqual(updated.cleanup, [0]);
  const config = JSON.parse(updated.storage['ytaf-configuration']);
  assert.strictEqual(config.ttcVideoCleanup, 0);
  config.ttcVideoCleanup = 2;
  const later = run(config, 'android');
  assert.deepStrictEqual(later.cleanup, [2]);
  const tv = run({ttcVideoCleanup: 3, ttcAudioDefaultsVersion: 4}, 'tvos');
  assert.deepStrictEqual(tv.cleanup, [0]);
  const tvLater = run({ttcVideoCleanup: 3, ttcAudioDefaultsVersion: 4,
                       ttcVideoCleanupOffReset: true}, 'tvos');
  assert.deepStrictEqual(tvLater.cleanup, [3]);
}
console.log('video_cleanup_script_test: off by default OK');
