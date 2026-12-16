// Tests for the 4K / HDR thumbnail badges
// (third_party/blink/renderer/core/dom/tizentube_quality_badge_script.h).
//
//   node .github/tizentube/tests/quality_badge_test.js
//
// Needs Playwright with Chromium. Loads a page shaped like YouTube's TV home
// screen (thumbnails as <img> and as background-image), answers the player
// requests with made-up formats, and checks the badges.
'use strict';
const fs = require('fs');
const path = require('path');
const assert = require('assert');
const { chromium } = require('playwright');

const header = fs.readFileSync(path.join(__dirname,
    '../../../third_party/blink/renderer/core/dom/tizentube_quality_badge_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

const fmt = (w, h, label, extra) => Object.assign(
    { mimeType: 'video/webm; codecs="vp9"', width: w, height: h, qualityLabel: label }, extra || {});
const PLAYER = {
  UHDUHDUHD01: [fmt(1920, 1080, '1080p'), fmt(3840, 2160, '2160p60')],
  HDRHDRHDR01: [fmt(3840, 2160, '2160p60 HDR', { colorInfo: {
      transferCharacteristics: 'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084' } })],
  HDONLYHD001: [fmt(1920, 1080, '1080p'), fmt(1280, 720, '720p')],
  SCOPEUHD001: [fmt(3840, 1608, '2160p')],
  VERTUHD0001: [fmt(2160, 3840, '2160p')],
  EIGHTK00001: [fmt(7680, 4320, '4320p')],
  HLG1080P001: [fmt(1920, 1080, '1080p HDR', { colorInfo: {
      transferCharacteristics: 'COLOR_TRANSFER_CHARACTERISTICS_ARIB_STD_B67' } })],
  RECYCLED001: [fmt(3840, 2160, '2160p')],
  BIGHERO0001: [fmt(3840, 2160, '2160p')],
  UPNEXTUHD01: [fmt(3840, 2160, '2160p')],
  APPLOADED01: [fmt(3840, 2160, '2160p HDR')],
  LEANBACK001: [fmt(3840, 2160, '2160p60 HDR')],
  LEANBACK002: [fmt(1920, 1080, '1080p')],
};

const tiles = [
  ['img', 'UHDUHDUHD01'], ['bg', 'HDRHDRHDR01'], ['img', 'HDONLYHD001'],
  ['bg', 'SCOPEUHD001'], ['img', 'VERTUHD0001'], ['img', 'EIGHTK00001'],
  ['bg', 'HLG1080P001'], ['bg', 'FAILING0001'], ['img', 'RECYCLED001'],
];
const html = `<!DOCTYPE html><html><head><style>
  body { margin: 0; background: #111; width: 1920px; height: 1080px; }
  .tile { display: inline-block; width: 400px; height: 225px; margin: 10px; }
  .thumb { width: 100%; height: 100%; background-size: cover; }
  img.thumb { display: block; }
  .hero { position: absolute; top: 0; left: 0; width: 1920px; height: 1080px; z-index: -1; }
</style></head><body>
${tiles.map(([kind, id], i) => kind === 'img'
    ? `<div class="tile" id="t${i}"><div class="wrap"><img class="thumb" src="https://i.ytimg.com/vi/${id}/hqdefault.jpg?sqp=x"></div></div>`
    : `<div class="tile" id="t${i}"><div class="thumb" style="background-image: url(&quot;https://i.ytimg.com/vi_webp/${id}/maxresdefault.webp&quot;)"></div></div>`).join('')}
${['LEANBACK001', 'LEANBACK002'].map((id, i) => `
<ytlr-tile-renderer class="tile" id="l${i}" style="width: 480px; height: 400px">
  <ytlr-tile-header-renderer style="display: block; width: 480px; height: 270px">
    <div><div><ytlr-thumbnail-details style="display: block; width: 480px; height: 270px; background-image: url(&quot;https://i.ytimg.com/vi/${id}/hq720.jpg?sqp=x&amp;rs=y&quot;)"></ytlr-thumbnail-details></div></div>
    <ytlr-thumbnail-overlay-time-status-renderer><span><yt-formatted-string>17:55</yt-formatted-string></span></ytlr-thumbnail-overlay-time-status-renderer>
  </ytlr-tile-header-renderer>
  <ytlr-tile-metadata-renderer style="display: block; color: #aaa; font: 20px Arial">
    <div><yt-formatted-string>Titre de la vidéo</yt-formatted-string></div>
    <div><span><yt-formatted-string>Chaîne</yt-formatted-string></span></div>
    <div><span><yt-formatted-string>12 k vues</yt-formatted-string></span><span> • </span><span><yt-formatted-string>il y a 2 jours</yt-formatted-string></span></div>
  </ytlr-tile-metadata-renderer>
</ytlr-tile-renderer>`).join('')}
<div class="hero" style="background-image: url(https://i.ytimg.com/vi/BIGHERO0001/maxresdefault.jpg)"></div>
<ytlr-up-next-hero id="upnext" style="position: absolute; top: 0; right: 0; display: block; width: 860px; height: 480px">
  <div><ytlr-thumbnail-details style="display: block; width: 860px; height: 480px; background-image: url(&quot;https://i.ytimg.com/vi/UPNEXTUHD01/maxresdefault.jpg&quot;)"></ytlr-thumbnail-details></div>
</ytlr-up-next-hero>
</body></html>`;

(async () => {
  const browser = await chromium.launch();
  const page = await browser.newPage({ viewport: { width: 1920, height: 1080 } });
  const requested = [];
  await page.route('https://i.ytimg.com/**', r => r.fulfill({ status: 404, body: '' }));
  await page.route('https://www.youtube.com/youtubei/v1/player**', async r => {
    const body = JSON.parse(r.request().postData());
    const h = r.request().headers();
    requested.push(body.videoId);
    assert.strictEqual(body.context.client.clientName, 'TVHTML5');
    if (body.videoId !== 'APPLOADED01' && body.videoId !== 'UPNEXTUHD01') {
      // Same identity as the app's own request.
      assert.strictEqual(h['authorization'], 'Bearer test-token');
      assert.strictEqual(h['x-goog-visitor-id'], 'visitor-1');
      assert.strictEqual(body.context.client.visitorData, 'visitor-1');
      assert(!('connection' in h) || h['connection'] !== 'x');
    }
    if (body.videoId === 'FAILING0001') return r.fulfill({ status: 500, body: '' });
    const formats = PLAYER[body.videoId];
    r.fulfill({ status: 200, contentType: 'application/json', body: JSON.stringify({
      playabilityStatus: { status: 'OK' },
      videoDetails: { videoId: body.videoId },
      streamingData: { adaptiveFormats: formats.concat([
        { mimeType: 'audio/webm; codecs="opus"', bitrate: 160000 }]) } }) });
  });
  await page.route('https://tv.test/', r => r.fulfill({ status: 200, contentType: 'text/html', body: html }));
  await page.route('https://www.youtube.com/youtubei/v1/browse**', r => r.fulfill({ status: 200, body: '{}' }));
  // What the app does: a youtubei request with its account headers.
  const appRequest = () => page.evaluate(() => new Promise(done => {
    const x = new XMLHttpRequest();
    x.open('POST', 'https://www.youtube.com/youtubei/v1/browse?prettyPrint=false');
    x.setRequestHeader('Content-Type', 'application/json');
    x.setRequestHeader('Authorization', 'Bearer test-token');
    x.setRequestHeader('X-Goog-Visitor-Id', 'visitor-1');
    x.setRequestHeader('X-Goog-Request-Time', '1700000000');
    x.onloadend = done;
    x.send(JSON.stringify({ context: { client: { clientName: 'TVHTML5',
        clientVersion: '7.1', visitorData: 'visitor-1' } }, browseId: 'default' }));
  }));
  await page.goto('https://tv.test/');
  await page.evaluate(js);

  // Nothing is asked before the app has made a request of its own.
  await page.waitForTimeout(1300);
  assert.strictEqual(requested.length, 0, 'no anonymous request');
  await appRequest();

  const badges = () => page.evaluate(() => {
    const out = {};
    document.querySelectorAll('.tile').forEach(t => {
      const b = t.querySelector('.ttc-quality-badge');
      out[t.id] = !b ? '' : b.children.length ?
          [...b.children].map(c => c.textContent).join(' ') : b.textContent;
    });
    out.hero = document.querySelector('.hero .ttc-quality-badge') ? 'badge' : '';
    out.upnext = document.querySelector('#upnext .ttc-quality-badge') ? 'badge' : '';
    return out;
  });

  await page.waitForFunction(() => window.__ttcQualityBadge.state().requests >= 11, null, { timeout: 15000 });
  await page.waitForTimeout(1500);
  let b = await badges();
  console.log(b);
  assert.deepStrictEqual(b, {
    t0: '4K', t1: '4K HDR', t2: '', t3: '4K', t4: '4K', t5: '8K', t6: 'HDR',
    t7: '', t8: '4K', l0: '4K HDR', l1: '', hero: '', upnext: '' });

  // Leanback tiles: in the metadata line, right after the date, not on the
  // thumbnail.
  const inline = await page.evaluate(() => {
    const b = document.querySelector('#l0 .ttc-quality-badge');
    const date = [...document.querySelectorAll('#l0 yt-formatted-string')].pop();
    return { inMeta: !!b.closest('ytlr-tile-metadata-renderer'),
             afterDate: b.previousElementSibling === date.parentElement || b.previousElementSibling === date,
             onThumb: !!document.querySelector('#l0 ytlr-thumbnail-details .ttc-quality-badge'),
             sameRow: Math.abs(b.getBoundingClientRect().top - date.getBoundingClientRect().top) < 12 };
  });
  assert.deepStrictEqual(inline, { inMeta: true, afterDate: true, onThumb: false, sameRow: true });
  assert(!requested.includes('BIGHERO0001'), 'full screen picture must be skipped');
  // The "up next" picture at the end of a video (not a tile): no badge, even
  // once the video is known (the app's own player answer for it).
  assert(!requested.includes('UPNEXTUHD01'), 'up next picture must be skipped');

  // Badge placement: inside the thumbnail, bottom left, size from its width.
  const box = await page.evaluate(() => {
    const b = document.querySelector('#t1 .ttc-quality-badge').getBoundingClientRect();
    const t = document.querySelector('#t1 .thumb').getBoundingClientRect();
    return { b: [b.left, b.bottom, b.height], t: [t.left, t.bottom] };
  });
  assert(box.b[0] > box.t[0] && box.b[0] < box.t[0] + 20, 'left edge');
  assert(box.b[1] < box.t[1] && box.b[1] > box.t[1] - 20, 'bottom edge');
  assert(box.b[2] > 18 && box.b[2] < 40, 'height ' + box.b[2]);

  // Recycled tile: the thumbnail now shows a 1080p video, the badge goes.
  await page.evaluate(() => {
    document.querySelector('#t8 img').src = 'https://i.ytimg.com/vi/HDONLYHD001/hqdefault.jpg';
  });
  await page.waitForTimeout(1300);
  b = await badges();
  assert.strictEqual(b.t8, '');

  // No video is asked twice.
  assert.strictEqual(new Set(requested).size, requested.length, 'duplicates: ' + requested);

  // Cache: a reload asks nothing again (except the failed one, not cached).
  const before = requested.length;
  await page.goto('https://tv.test/');
  await page.evaluate(js);
  await appRequest();
  await page.waitForTimeout(1500);
  b = await badges();
  assert.strictEqual(b.t1, '4K HDR');
  assert.deepStrictEqual(requested.slice(before), ['FAILING0001']);

  // Player answers fetched by the app itself are reused: no request of ours.
  const n0 = requested.length;
  await page.evaluate(() => fetch('https://www.youtube.com/youtubei/v1/player?prettyPrint=false', {
    method: 'POST', body: JSON.stringify({ context: { client: { clientName: 'TVHTML5' } },
                                           videoId: 'APPLOADED01' }) }).then(r => r.text()));
  await page.evaluate(() => {
    const t = document.createElement('div');
    t.className = 'tile'; t.id = 'tapp';
    t.innerHTML = '<div class="thumb" style="background-image: url(https://i.ytimg.com/vi/APPLOADED01/hq720.jpg)"></div>';
    document.body.appendChild(t);
  });
  await page.waitForTimeout(1300);
  b = await badges();
  assert.strictEqual(b.tapp, '4K HDR');
  assert.deepStrictEqual(requested.slice(n0), ['APPLOADED01'], 'only the app asked');
  assert.strictEqual((await page.evaluate(() => window.__ttcQualityBadge.state())).learned, 1);

  // The app plays the "up next" video (its 4K answer is learned): its big
  // picture still gets no badge.
  await page.evaluate(() => fetch('https://www.youtube.com/youtubei/v1/player?prettyPrint=false', {
    method: 'POST', body: JSON.stringify({ context: { client: { clientName: 'TVHTML5' } },
                                           videoId: 'UPNEXTUHD01' }) }).then(r => r.text()));
  await page.waitForTimeout(1300);
  assert.strictEqual((await page.evaluate(() => window.__ttcQualityBadge.state())).learned, 2);
  assert.strictEqual((await badges()).upnext, '');

  // Turned off from the configuration.
  await page.evaluate(() => window.__ttcQualityBadge.setEnabled(false));
  await page.waitForTimeout(1200);
  b = await badges();
  assert(Object.values(b).every(v => v === ''), 'all badges removed');
  const conf = await page.evaluate(() => JSON.parse(localStorage.getItem('ytaf-configuration')));
  assert.strictEqual(conf.ttcQualityBadge, false);

  // Unit checks.
  const unit = await page.evaluate(() => {
    const q = window.__ttcQualityBadge;
    return {
      id1: q._idOf('https://dearrow-thumb.ajay.app/api/v1/getThumbnail?videoID=abcdefghijk&time=3'),
      wrongId: q._qualityOf({ videoDetails: { videoId: 'x' }, streamingData: { adaptiveFormats: [] } }, 'y'),
      botCheck: q._qualityOf({ playabilityStatus: { status: 'LOGIN_REQUIRED' } }, 'y'),
      removed: q._qualityOf({ playabilityStatus: { status: 'ERROR' } }, 'y'),
    };
  });
  assert.deepStrictEqual(unit, { id1: 'abcdefghijk', wrongId: null, botCheck: null, removed: 0 });

  await browser.close();
  console.log('quality badge tests: OK');
})().catch(e => { console.error(e); process.exit(1); });
