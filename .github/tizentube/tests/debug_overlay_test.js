// Tests for the audio part of the debug overlay
// (third_party/blink/renderer/core/dom/tizentube_debug_overlay_script.h).
//
//   node .github/tizentube/tests/debug_overlay_test.js
//
// Runs the script with small stubs for the browser APIs and checks the lines
// it would show.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const root = path.join(__dirname, '../../..');
const header = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/tizentube_debug_overlay_script.h'),
    'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

// YouTube's usual audio offer for a music video.
function audioFormats() {
  return [
    {itag: 251, mimeType: 'audio/webm; codecs="opus"', bitrate: 150000,
     averageBitrate: 135000, contentLength: '3375000',
     approxDurationMs: '200000', audioQuality: 'AUDIO_QUALITY_MEDIUM',
     audioSampleRate: '48000', audioChannels: 2, loudnessDb: -1.5},
    {itag: 250, mimeType: 'audio/webm; codecs="opus"', bitrate: 80000,
     averageBitrate: 70000, contentLength: '1750000',
     approxDurationMs: '200000', audioQuality: 'AUDIO_QUALITY_LOW',
     audioSampleRate: '48000', audioChannels: 2},
    {itag: 249, mimeType: 'audio/webm; codecs="opus"', bitrate: 60000,
     averageBitrate: 50000, contentLength: '1250000',
     approxDurationMs: '200000', audioQuality: 'AUDIO_QUALITY_LOW',
     audioSampleRate: '48000', audioChannels: 2},
    {itag: 140, mimeType: 'audio/mp4; codecs="mp4a.40.2"', bitrate: 130000,
     averageBitrate: 129000, contentLength: '3225000',
     approxDurationMs: '200000', audioQuality: 'AUDIO_QUALITY_MEDIUM',
     audioSampleRate: '44100', audioChannels: 2},
    {itag: 139, mimeType: 'audio/mp4; codecs="mp4a.40.5"', bitrate: 50000,
     averageBitrate: 48000, contentLength: '1200000',
     approxDurationMs: '200000', audioQuality: 'AUDIO_QUALITY_LOW',
     audioSampleRate: '22050', audioChannels: 2},
    {itag: 248, mimeType: 'video/webm; codecs="vp9"', bitrate: 3000000,
     width: 1920, height: 1080, fps: 30, qualityLabel: '1080p'},
  ];
}

function run(opts) {
  opts = opts || {};
  const video = {videoWidth: 1920, videoHeight: 1080, currentTime: 1,
                 paused: false, playbackRate: 1,
                 buffered: {length: 0}, getVideoPlaybackQuality: () =>
                     ({droppedVideoFrames: 0, totalVideoFrames: 100})};
  const player = opts.player || null;
  function element() {
    return {style: {}, childNodes: [], appendChild(c) { this.childNodes.push(c); },
            textContent: ''};
  }
  const opened = [];
  function XMLHttpRequest() {}
  XMLHttpRequest.prototype.open = function(method, url) { opened.push(url); };
  const window = {
    XMLHttpRequest,
    fetch: (input) => Promise.resolve(input),
    h5vcc: {tizentube: {
      GetDebugStats: () => JSON.stringify(opts.native || {}),
      SetDebugStatsEnabled() {},
    }},
  };
  const document = {
    hidden: false,
    body: element(),
    createElement: element,
    querySelector: (sel) => (sel === 'video' ? video : null),
    querySelectorAll: () => (player ? [player] : []),
  };
  const sandbox = {window, document, console: {log() {}, warn() {}},
                   setInterval: () => 1, clearInterval() {}};
  window.window = window;
  vm.createContext(sandbox);
  vm.runInContext(js, sandbox);
  // The app parses its player response with JSON.parse.
  if (opts.formats !== false) {
    vm.runInContext('JSON.parse(' + JSON.stringify(JSON.stringify({
      videoDetails: {videoId: 'abc'},
      streamingData: {adaptiveFormats: opts.formats || audioFormats()},
    })) + ')', sandbox);
  }
  for (const url of opts.requests || []) {
    const xhr = new window.XMLHttpRequest();
    xhr.open('POST', url);
  }
  const overlay = window.__ttcDebugOverlay;
  return {lines: overlay.collect(), overlay, opened, window};
}

function text(lines) {
  return lines.map((l) => l[0]).join('\n');
}
function lineWith(lines, part) {
  return lines.find((l) => l[0].indexOf(part) >= 0);
}

const WARN = '#ffcc4d';
let passed = 0;
function test(name, fn) {
  fn();
  passed++;
  console.log('ok - ' + name);
}

test('the played itag comes from the media requests', () => {
  const {lines, opened} = run({
    requests: ['https://rr1---sn.googlevideo.com/videoplayback?expire=1&' +
               'itag=250&clen=1750000&dur=200.001&mime=audio%2Fwebm&rn=3'],
  });
  assert.strictEqual(opened.length, 1, 'the request still goes out');
  const all = text(lines);
  assert.match(all, /AUDIO .*itag 250/);
  assert.match(all, /Flux itag 250 opus · 48 kHz · stéréo · qualité basse \[requêtes\]/);
  assert.match(all, /annoncé 70\skb\/s · fichier 70\skb\/s/);
  // The best offer is 251, not played: shown as a warning.
  const offered = lineWith(lines, 'Proposés');
  assert.ok(offered[0].indexOf('251 opus 135k') >= 0, offered[0]);
  assert.ok(offered[0].indexOf('▶250 opus 70k') >= 0, offered[0]);
  assert.strictEqual(offered[1], WARN);
  assert.match(all, /YouTube ne joue pas son meilleur flux \(itag 251, 135\skb\/s\)/);
});

test('the player report wins, and the best stream is not a warning', () => {
  const player = {getStatsForNerds: () =>
      ({codecs: 'vp09.00.40.08 (248) / opus (251)'})};
  const {lines} = run({
    player,
    requests: ['https://x.googlevideo.com/videoplayback?itag=250&clen=1750000' +
               '&dur=200&mime=audio%2Fwebm'],
  });
  const all = text(lines);
  assert.match(all, /Flux itag 251 opus · 48 kHz · stéréo · qualité moyenne \[lecteur\]/);
  assert.doesNotMatch(all, /ne joue pas/);
  assert.notStrictEqual(lineWith(lines, 'Proposés')[1], WARN);
});

test('getVideoStats() afmt is used too', () => {
  const player = {getVideoStats: () => ({afmt: '140', fmt: '248'})};
  const all = text(run({player}).lines);
  assert.match(all, /Flux itag 140 aac · 44,1 kHz/);
});

test('native measurements: real bitrate, codec, bandwidth, output', () => {
  const {lines} = run({
    player: {getVideoStats: () => ({afmt: '251'})},
    native: {
      audio: {path: 'PCM (AVSampleBufferAudioRenderer)', codec: 'opus',
              format: '2 ch, 48000 Hz', encodedKbps: 131.2,
              encodedAvgKbps: 129.8, encodedSeconds: 42,
              codecDetail: 'Opus CELT, bande 20 kHz, trames de 20 ms, stéréo',
              output: 'HDMI (LG TV) · 48000 Hz · 2 canaux'},
      bandwidth: {inHz: 20250, outHz: 20438},
    },
  });
  const all = text(lines);
  assert.match(all, /Débit réel 131\skb\/s \(moy\. 130\skb\/s sur 42 s\) · annoncé 135\skb\/s · fichier 135\skb\/s/);
  assert.match(all, /Codec Opus CELT, bande 20 kHz, trames de 20 ms, stéréo/);
  assert.match(all, /Bande passante 20,3 kHz → après effets 20,4 kHz/);
  assert.match(all, /Sortie HDMI \(LG TV\) · 48000 Hz · 2 canaux/);
  assert.notStrictEqual(lineWith(lines, 'Débit réel')[1], WARN);
});

test('low quality is flagged: 64 kb/s, HE-AAC, narrow band, Bluetooth', () => {
  const {lines} = run({
    player: {getVideoStats: () => ({afmt: '139'})},
    native: {
      audio: {codec: 'aac', encodedKbps: 48, codecDetail: 'HE-AAC (SBR)',
              output: 'Bluetooth (AirPods) · 48000 Hz · 2 canaux'},
      bandwidth: {inHz: 11000, outHz: -1},
    },
  });
  const all = text(lines);
  assert.match(all, /Flux itag 139 he-aac · 22,1 kHz/);
  assert.strictEqual(lineWith(lines, 'Débit réel 48\u00a0kb/s')[1], WARN);
  assert.strictEqual(lineWith(lines, 'Codec HE-AAC')[1], WARN);
  assert.strictEqual(lineWith(lines, 'Bande passante 11,0 kHz')[1], WARN);
  assert.strictEqual(lineWith(lines, 'Sortie Bluetooth')[1], WARN);
});

test('the bandwidth shown is the highest of the last measurements', () => {
  const native = {audio: {codec: 'opus'}, bandwidth: {inHz: 17400, outHz: -1}};
  const {overlay} = run({native});
  native.bandwidth = {inHz: 9000, outHz: -1};
  const all = text(overlay.collect());
  assert.match(all, /Bande passante 17,4 kHz/);
});

test('without the itag, a guess by codec is marked as such', () => {
  const all = text(run({native: {audio: {codec: 'opus'}}}).lines);
  assert.match(all, /\[supposé \(même codec\)\]/);
});

test('SABR without player report: unknown stream', () => {
  const all = text(run({
    formats: false,
    requests: ['https://x.googlevideo.com/videoplayback?sabr=1&rn=1'],
  }).lines);
  assert.match(all, /Flux : inconnu \(YouTube en SABR/);
});

test('fetch() requests are seen too', async () => {
  const {overlay, window} = run({});
  const sent = window.fetch('https://x.googlevideo.com/videoplayback?' +
                            'itag=140&clen=3225000&dur=200&mime=audio%2Fmp4');
  assert.ok(sent instanceof Object, 'the request still goes out');
  assert.strictEqual(overlay.snapshot().requested.audio.itag, '140');
  assert.match(text(overlay.collect()), /Flux itag 140 aac .*\[requêtes\]/);
});

test('video offer: a higher definition not played is a warning', () => {
  const formats = audioFormats().concat([
    {itag: 271, mimeType: 'video/webm; codecs="vp9"', bitrate: 9000000,
     width: 2560, height: 1440, fps: 30, qualityLabel: '1440p'},
    {itag: 137, mimeType: 'video/mp4; codecs="avc1.640028"', bitrate: 4000000,
     width: 1920, height: 1080, fps: 30, qualityLabel: '1080p'},
    {itag: 399, mimeType: 'video/mp4; codecs="av01.0.08M.08"',
     bitrate: 2000000, width: 1920, height: 1080, fps: 30,
     qualityLabel: '1080p'},
  ]);
  const {lines} = run({formats});
  const offered = lines.find((l) => /^ {2}Proposés 271/.test(l[0]));
  assert.ok(offered, text(lines));
  assert.match(offered[0], /271 vp9 1440p 9000k · 137 avc 1080p 4000k/);
  assert.strictEqual(offered[1], WARN);
  assert.match(text(lines),
               /YouTube ne joue pas la meilleure définition \(itag 271, 1440p\)/);
});

test('video offer: nothing better, no warning', () => {
  const formats = audioFormats().concat([
    {itag: 247, mimeType: 'video/webm; codecs="vp9"', bitrate: 1500000,
     width: 1280, height: 720, fps: 30, qualityLabel: '720p'},
  ]);
  const {lines} = run({formats});
  const offered = lines.find((l) => /^ {2}Proposés 248/.test(l[0]));
  assert.ok(offered, text(lines));
  assert.notStrictEqual(offered[1], WARN);
  assert.doesNotMatch(text(lines), /meilleure définition/);
});

test('the picture cleanup status is shown', () => {
  const {lines} = run({native: {video: {
    cleanup: 'moyen · 1920×1080 en 10 bits (1,2 ms/image)'}}});
  const line = lineWith(lines, 'Nettoyage');
  assert.strictEqual(line[0],
                     '  Nettoyage moyen · 1920×1080 en 10 bits (1,2 ms/image)');
  const slow = lineWith(run({native: {video: {
    cleanup: 'arrêté, trop lent (30,0 ms/image pour 33,3 ms entre images)'}}})
                            .lines, 'Nettoyage');
  assert.strictEqual(slow[1], WARN);
});

console.log(passed + ' tests passed');
