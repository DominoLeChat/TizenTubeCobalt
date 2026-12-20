// Tests for the launcher recommendations script
// (third_party/blink/renderer/core/dom/tizentube_launcher_script.h).
//
//   node .github/tizentube/tests/launcher_script_test.js
//
// Runs the script with small stubs for the browser APIs, feeds it a home page
// response, and checks what reaches h5vcc.tizentube.SetLauncherRecommendations.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');
const same = (a, b) => assert.strictEqual(JSON.stringify(a), JSON.stringify(b));

const header = fs.readFileSync(path.join(__dirname,
    '../../../third_party/blink/renderer/core/dom/tizentube_launcher_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

function tile(id, title, channel, extra) {
  return Object.assign({
    tileRenderer: {
      contentType: 'TILE_CONTENT_TYPE_VIDEO',
      contentId: id,
      onSelectCommand: { watchEndpoint: { videoId: id } },
      header: { tileHeaderRenderer: {
        thumbnail: { thumbnails: [
          { url: `https://i.ytimg.com/vi/${id}/default.jpg`, width: 120 },
          { url: `https://i.ytimg.com/vi/${id}/hqdefault.jpg?sqp=x`, width: 480 }] },
        thumbnailOverlays: [{ thumbnailOverlayTimeStatusRenderer: {
          text: { simpleText: '12:34' }, style: 'DEFAULT' } }] } },
      metadata: { tileMetadataRenderer: {
        title: { simpleText: title },
        lines: [{ lineRenderer: { items: [
          { lineItemRenderer: { text: { runs: [{ text: channel }] } } }] } }] } }
    }
  }, extra || {});
}

function lockup(id, title, channel) {
  return { lockupViewModel: {
    contentType: 'LOCKUP_CONTENT_TYPE_VIDEO', contentId: id,
    contentImage: { thumbnailViewModel: {
      image: { sources: [{ url: `https://i.ytimg.com/vi/${id}/hq720.jpg`, width: 1280 }] },
      overlays: [{ thumbnailOverlayBadgeViewModel: { thumbnailBadges: [
        { thumbnailBadgeViewModel: { text: '3:21' } }] } }] } },
    metadata: { lockupMetadataViewModel: {
      title: { content: title },
      metadata: { contentMetadataViewModel: { metadataRows: [
        { metadataParts: [{ text: { content: channel } }] }] } } } },
    rendererContext: { commandContext: { onTap: { innertubeCommand: {
      watchEndpoint: { videoId: id } } } } }
  } };
}

const ageTile = tile('AAAAAAAAAA4', 'Full movie', 'Channel');
ageTile.tileRenderer.header.tileHeaderRenderer.badges =
    [{ metadataBadgeRenderer: { style: 'BADGE_STYLE_TYPE_AGE_RESTRICTED', label: '18+' } }];
const shortTile = tile('AAAAAAAAAA5', 'Short', 'X');
shortTile.tileRenderer.onSelectCommand = { reelWatchEndpoint: { videoId: 'AAAAAAAAAA5' } };

const home = { contents: { tvBrowseRenderer: { content: { tvSurfaceContentRenderer: {
  content: { sectionListRenderer: { contents: [
    { shelfRenderer: { title: { simpleText: 'Recommended' }, content: { horizontalListRenderer: {
      items: [
        tile('AAAAAAAAAA1', 'A pancake recipe', 'Cooking'),
        tile('AAAAAAAAAA2', 'Top 10 Sexy moments', 'Clips'),
        tile('AAAAAAAAAA3', 'Vidéo érotique', 'Clips'),  // French, with accents
        ageTile, shortTile,
        tile('AAAAAAAAAA6', 'Essex travel guide', 'Travel'),   // "sex" inside a word
        tile('AAAAAAAAAA7', 'Video blocked by the test', 'X'),
        tile('AAAAAAAAAA8', 'Unknown', 'X'),
        tile('AAAAAAAAAA1', 'Duplicate', 'Cooking'),
      ] } } } },
    { shelfRenderer: { tvhtml5ShelfRendererType: 'TVHTML5_SHELF_RENDERER_TYPE_SHORTS',
      title: { simpleText: 'Shorts' }, content: { horizontalListRenderer: {
        items: [tile('AAAAAAAAAA9', 'Short shelf', 'X')] } } } },
    { shelfRenderer: { title: { runs: [{ text: 'Subscriptions' }] },
      content: { horizontalListRenderer: { items: [lockup('BBBBBBBBBB1', 'Lockup video', 'Chan')] } } } },
  ] } } } } } } };

// Player answers for the anonymous check.
const player = {
  AAAAAAAAAA1: { playabilityStatus: { status: 'OK' } },
  AAAAAAAAAA6: { playabilityStatus: { status: 'OK' } },
  AAAAAAAAAA7: { playabilityStatus: { status: 'LOGIN_REQUIRED', reason: 'Sign in to confirm your age' } },
  AAAAAAAAAA8: { playabilityStatus: { status: 'LOGIN_REQUIRED', reason: "Sign in to confirm you're not a bot" } },
  BBBBBBBBBB1: { playabilityStatus: { status: 'OK' } },
};

let sent = null, playerCalls = [], playerBodies = [];
const storage = {};
class FakeImage {
  set src(u) {
    this.naturalWidth = /maxresdefault/.test(u) && /AAAAAAAAAA1/.test(u) ? 1280 :
                        /hq720/.test(u) && /BBBBBBBBBB1/.test(u) ? 1280 : 120;
    setTimeout(() => this.onload && this.onload(), 1);
  }
}
const sandbox = {
  console: { info() {}, log() {}, warn() {}, error() {} },
  setTimeout, clearTimeout, Promise, JSON, Date, RegExp, Object, Array, String,
  Image: FakeImage,
  localStorage: { getItem: k => storage[k] || null, setItem: (k, v) => { storage[k] = v; } },
  XMLHttpRequest: function() {},
  fetch(url, init) {
    if (url.indexOf('/youtubei/v1/player') >= 0) {
      const body = JSON.parse(init.body);
      playerCalls.push(body.videoId);
      playerBodies.push(body);
      assert.strictEqual(init.credentials, 'omit');
      const r = player[body.videoId] || { playabilityStatus: { status: 'ERROR' } };
      return Promise.resolve({ ok: true, text: () => Promise.resolve(JSON.stringify(r)) });
    }
    return Promise.resolve({ ok: false });
  },
  h5vcc: { tizentube: { SetLauncherRecommendations(s) { sent = JSON.parse(s); } } },
  ytcfg: { get: n => n === 'INNERTUBE_CONTEXT' ?
      { client: { clientName: 'TVHTML5', clientVersion: '7.1', hl: 'fr', gl: 'FR' } } : undefined },
};
sandbox.window = sandbox;
sandbox.XMLHttpRequest.prototype = { open() {}, send() {} };
vm.createContext(sandbox);
vm.runInContext(js, sandbox);
const L = sandbox.__ttcLauncher;

// Request detection.
assert(L._isHomeRequest('{"context":{},"browseId":"default"}'));
assert(L._isHomeRequest('{"browseId": "FEwhat_to_watch"}'));
assert(!L._isHomeRequest('{"browseId":"FEsubscriptions"}'));
assert(!L._isHomeRequest('{"browseId":"default","continuation":"x"}'));

// Parsing.
const all = L._collect(home);
same(all.map(v => v.id), ['AAAAAAAAAA1', 'AAAAAAAAAA2', 'AAAAAAAAAA3',
  'AAAAAAAAAA4', 'AAAAAAAAAA6', 'AAAAAAAAAA7', 'AAAAAAAAAA8', 'BBBBBBBBBB1']);
assert.strictEqual(all[0].channel, 'Cooking');
assert.strictEqual(all[0].duration, '12:34');
assert.strictEqual(all[0].shelf, 'Recommended');
assert.strictEqual(all[7].channel, 'Chan');
assert.strictEqual(all[7].shelf, 'Subscriptions');

// Local filter.
const local = all.filter(L._passesLocalFilter).map(v => v.id);
same(local, ['AAAAAAAAAA1', 'AAAAAAAAAA6', 'AAAAAAAAAA7', 'AAAAAAAAAA8', 'BBBBBBBBBB1']);

// Player verdicts.
assert.strictEqual(L._verdictOf({ playabilityStatus: { status: 'OK' } }, 'x'), true);
assert.strictEqual(L._verdictOf({ playabilityStatus: { status: 'CONTENT_CHECK_REQUIRED' } }, 'x'), false);
assert.strictEqual(L._verdictOf({ playabilityStatus: { status: 'OK' },
  microformat: { playerMicroformatRenderer: { isFamilySafe: false } } }, 'x'), false);
assert.strictEqual(L._verdictOf({ playabilityStatus: { status: 'UNPLAYABLE',
  // French age restriction message.
  reason: 'Cette vidéo est soumise à une limite d\'âge' } }, 'x'), false);
assert.strictEqual(L._verdictOf({ playabilityStatus: { status: 'LOGIN_REQUIRED',
  reason: "Sign in to confirm you're not a bot" } }, 'x'), null);
assert.strictEqual(L._verdictOf({}, 'x'), null);

// Full run through the XHR hook path is browser-only; drive process() via refresh().
sandbox.__ttcLauncher.refresh();  // no home yet: nothing happens
assert.strictEqual(sent, null);

// Simulate the page's fetch of the home page, in a fresh page whose fetch also
// serves the browse request.
const page = Object.assign({}, sandbox);
page.fetch = function(url, init) {
  if (url.indexOf('/youtubei/v1/browse') >= 0) {
    return Promise.resolve({ ok: true, clone() { return { text: () => Promise.resolve(JSON.stringify(home)) }; } });
  }
  return sandbox.fetch(url, init);
};
page.window = page;
delete page.__ttcLauncher;
vm.createContext(page);
vm.runInContext(js, page);
page.fetch('https://www.youtube.com/youtubei/v1/browse?prettyPrint=false',
           { method: 'POST', body: '{"browseId":"default"}' });

setTimeout(() => {
  assert(sent, 'nothing sent to the launcher: ' + JSON.stringify(page.__ttcLauncher.state()));
  assert.strictEqual(sent.v, 1);
  same(sent.items.map(i => i.id), ['AAAAAAAAAA1', 'AAAAAAAAAA6', 'BBBBBBBBBB1']);
  assert.strictEqual(sent.items[0].thumb, 'https://i.ytimg.com/vi/AAAAAAAAAA1/maxresdefault.jpg');
  assert.strictEqual(sent.items[1].thumb, 'https://i.ytimg.com/vi/AAAAAAAAAA6/hqdefault.jpg?sqp=x');
  assert.strictEqual(sent.items[2].thumb, 'https://i.ytimg.com/vi/BBBBBBBBBB1/hq720.jpg');
  // Locked Restricted Mode in every check, and no check for locally filtered videos.
  assert(playerBodies.every(b => b.context.user.lockedSafetyMode === true));
  assert(!playerCalls.includes('AAAAAAAAAA2') && !playerCalls.includes('AAAAAAAAAA3'));
  // Verdicts cached: OK and blocked ones, not the unknown one.
  const cache = JSON.parse(storage['tizentube.launcher.verdicts']);
  assert.strictEqual(cache.AAAAAAAAAA1[0], 1);
  assert.strictEqual(cache.AAAAAAAAAA7[0], 0);
  assert(!('AAAAAAAAAA8' in cache));
  // Same list again within 5 minutes: not sent twice.
  sent = null;
  page.fetch('https://www.youtube.com/youtubei/v1/browse', { method: 'POST', body: '{"browseId":"default"}' });
  setTimeout(() => {
    assert.strictEqual(sent, null);
    page.__ttcLauncher.clear();
    same(sent.items, []);
    viaAppIdentity();
  }, 4300);
}, 4300);

// With the quality badge script's bridge (the app's own identity), checks go
// through it, with the app's context and Restricted Mode still locked on.
function viaAppIdentity() {
  delete storage['tizentube.launcher.verdicts'];
  const bridged = [];
  const page2 = Object.assign({}, sandbox);
  page2.fetch = function(url, init) {
    if (url.indexOf('/youtubei/v1/browse') >= 0) {
      return Promise.resolve({ ok: true, clone() { return { text: () => Promise.resolve(JSON.stringify(home)) }; } });
    }
    return sandbox.fetch(url, init);
  };
  page2.__ttcYoutubeRequest = {
    ready: () => true,
    context: () => ({ client: { clientName: 'TVHTML5', clientVersion: '7.1', visitorData: 'v1' },
                      user: { onBehalfOfUser: 'x' } }),
    post(endpoint, body) {
      assert.strictEqual(endpoint, 'player');
      bridged.push(body);
      const r = player[body.videoId] || { playabilityStatus: { status: 'ERROR' } };
      return Promise.resolve({ ok: true, text: () => Promise.resolve(JSON.stringify(r)) });
    }
  };
  page2.window = page2;
  delete page2.__ttcLauncher;
  vm.createContext(page2);
  vm.runInContext(js, page2);
  sent = null;
  const before = playerCalls.length;
  page2.fetch('https://www.youtube.com/youtubei/v1/browse', { method: 'POST', body: '{"browseId":"default"}' });
  setTimeout(() => {
    assert(bridged.length > 0, 'bridge not used');
    assert.strictEqual(playerCalls.length, before, 'no anonymous request');
    assert(bridged.every(b => b.context.user.lockedSafetyMode === true &&
                              b.context.user.onBehalfOfUser === 'x' &&
                              b.context.client.visitorData === 'v1'));
    same(sent.items.map(i => i.id), ['AAAAAAAAAA1', 'AAAAAAAAAA6', 'BBBBBBBBBB1']);
    switchedOff();
  }, 4300);
}

// "Home screen recommendations" off (ytaf-configuration
// ttcLauncherRecommendations = false): an empty list right away, the home
// page is ignored; back on, the last home page is sent again.
function switchedOff() {
  storage['ytaf-configuration'] = JSON.stringify({ ttcLauncherRecommendations: false });
  sent = null;
  const page3 = Object.assign({}, sandbox);
  page3.fetch = function(url, init) {
    if (url.indexOf('/youtubei/v1/browse') >= 0) {
      return Promise.resolve({ ok: true, clone() { return { text: () => Promise.resolve(JSON.stringify(home)) }; } });
    }
    return sandbox.fetch(url, init);
  };
  page3.window = page3;
  delete page3.__ttcLauncher;
  vm.createContext(page3);
  vm.runInContext(js, page3);
  same(sent && sent.items, []);
  sent = null;
  const before = playerCalls.length;
  page3.fetch('https://www.youtube.com/youtubei/v1/browse', { method: 'POST', body: '{"browseId":"default"}' });
  setTimeout(() => {
    assert.strictEqual(sent, null, 'nothing sent while off');
    assert.strictEqual(playerCalls.length, before, 'no checks while off');
    storage['ytaf-configuration'] = JSON.stringify({ ttcLauncherRecommendations: true });
    page3.__ttcLauncher._syncEnabled();
    setTimeout(() => {
      same(sent && sent.items.map(i => i.id), ['AAAAAAAAAA1', 'AAAAAAAAAA6', 'BBBBBBBBBB1']);
      // Off again: emptied at once.
      storage['ytaf-configuration'] = JSON.stringify({ ttcLauncherRecommendations: false });
      page3.__ttcLauncher._syncEnabled();
      same(sent.items, []);
      console.log('launcher_script_test: OK');
    }, 300);
  }, 4300);
}
