// Tests for the "now playing" information sent to the system
// (third_party/blink/renderer/core/dom/tizentube_now_playing_script.h).
//
//   node .github/tizentube/tests/now_playing_script_test.js
//
// Runs the script with small stubs for navigator.mediaSession and the player.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');

const root = path.join(__dirname, '../../..');
const header = fs.readFileSync(path.join(root,
    'third_party/blink/renderer/core/dom/tizentube_now_playing_script.h'), 'utf8');
const js = header.split('R"JS(')[1].split(')JS"')[0];

function run(opts) {
  opts = opts || {};
  const handlers = {};
  const setCalls = [];
  const calls = [];
  let tick = null;
  const session = {
    metadata: opts.metadata || null,
    setActionHandler(action, handler) {
      setCalls.push(action);
      if (handler) handlers[action] = handler;
      else delete handlers[action];
    },
  };
  class MediaMetadata {
    constructor(init) {
      this.title = init.title || '';
      this.artist = init.artist || '';
      this.album = init.album || '';
      this.artwork = init.artwork || [];
    }
  }
  let videoData = opts.videoData === undefined ?
      {video_id: 'dQw4w9WgXcQ', title: 'Never Gonna Give You Up', author: 'Rick Astley'} :
      opts.videoData;
  const player = {
    getVideoData: () => videoData,
    nextVideo: () => calls.push('next'),
    previousVideo: () => calls.push('previous'),
    seekTo: (t) => calls.push('seek ' + t),
  };
  const video = {src: 'blob:x', currentTime: 0};
  const document = {
    querySelectorAll: () => (opts.noPlayer ? [] : [player]),
    getElementsByTagName: () => [video],
  };
  const window = {
    location: {hostname: opts.host || 'www.youtube.com'},
    MediaMetadata,
  };
  const context = {
    window, document, navigator: {mediaSession: session}, MediaMetadata,
    console: {log() {}},
    setInterval(fn) { tick = fn; return 1; },
  };
  window.navigator = context.navigator;
  if (opts.beforeRun) opts.beforeRun(session);
  vm.runInNewContext(js, context);
  return {
    session, handlers, calls, setCalls, window,
    tick: () => tick && tick(),
    setVideo: (d) => { videoData = d; },
  };
}

// Fills title, channel and picture when the page gives nothing.
{
  const t = run();
  const m = t.session.metadata;
  assert.ok(m, 'metadata set');
  assert.strictEqual(m.title, 'Never Gonna Give You Up');
  assert.strictEqual(m.artist, 'Rick Astley');
  assert.deepStrictEqual(Array.from(m.artwork, (a) => a.src), [
    'https://i.ytimg.com/vi/dQw4w9WgXcQ/maxresdefault.jpg',
    'https://i.ytimg.com/vi/dQw4w9WgXcQ/hqdefault.jpg',
  ]);
  assert.deepStrictEqual(Object.keys(t.handlers).sort(),
      ['nexttrack', 'previoustrack', 'seekto']);
  t.handlers.nexttrack();
  t.handlers.previoustrack();
  t.handlers.seekto({seekTime: 42});
  assert.deepStrictEqual(t.calls, ['next', 'previous', 'seek 42']);
  assert.strictEqual(t.window.__ttcNowPlaying.state().last.updates, 1);
}

// No rewrite every second while nothing changes.
{
  const t = run();
  const first = t.session.metadata;
  t.tick();
  t.tick();
  assert.strictEqual(t.session.metadata, first);
  assert.strictEqual(t.window.__ttcNowPlaying.state().last.updates, 1);
}

// Next video: new title, channel and picture.
{
  const t = run();
  t.setVideo({video_id: 'abcdefghijk', title: 'Other', author: 'Channel'});
  t.tick();
  assert.strictEqual(t.session.metadata.title, 'Other');
  assert.strictEqual(t.session.metadata.artist, 'Channel');
  assert.ok(t.session.metadata.artwork[0].src.includes('/vi/abcdefghijk/'));
}

// The page's complete metadata for the same video is kept as it is.
{
  const page = {title: 'Never Gonna Give You Up', artist: 'Rick Astley',
    album: 'Whenever You Need Somebody',
    artwork: [{src: 'https://i.ytimg.com/vi/dQw4w9WgXcQ/sddefault.jpg'}]};
  const t = run({metadata: page});
  assert.strictEqual(t.session.metadata, page);
}

// The page's metadata without a picture gets one, its album is kept.
{
  const page = {title: 'Never Gonna Give You Up', artist: 'Rick Astley',
    album: 'Album', artwork: []};
  const t = run({metadata: page});
  assert.notStrictEqual(t.session.metadata, page);
  assert.strictEqual(t.session.metadata.album, 'Album');
  assert.strictEqual(t.session.metadata.artwork.length, 2);
}

// Stale metadata from the previous video is replaced.
{
  const page = {title: 'Old video', artist: 'Old channel', album: '',
    artwork: [{src: 'https://i.ytimg.com/vi/zzzzzzzzzzz/hqdefault.jpg'}]};
  const t = run({metadata: page});
  assert.strictEqual(t.session.metadata.title, 'Never Gonna Give You Up');
  assert.strictEqual(t.session.metadata.artist, 'Rick Astley');
  assert.ok(t.session.metadata.artwork[0].src.includes('dQw4w9WgXcQ'));
}

// A page that uses the media session itself keeps its own actions (they may
// be set before the script runs, where it cannot see them).
{
  const pageNext = () => {};
  const t = run({
    metadata: {title: 'Old', artist: '', album: '', artwork: []},
    beforeRun: (s) => { s.setActionHandler('nexttrack', pageNext); },
  });
  assert.strictEqual(t.handlers.nexttrack, pageNext);
  assert.strictEqual(t.handlers.previoustrack, undefined);
  assert.strictEqual(t.window.__ttcNowPlaying.state().pageUsesSession, true);
  // Its metadata is still completed.
  assert.strictEqual(t.session.metadata.title, 'Never Gonna Give You Up');
}

// Otherwise actions the page sets later win over ours, dropped ones get ours
// back.
{
  const t = run();
  const ourPrev = t.handlers.previoustrack;
  assert.ok(ourPrev);
  const pagePrev = () => {};
  t.session.setActionHandler('previoustrack', pagePrev);
  t.tick();
  assert.strictEqual(t.handlers.previoustrack, pagePrev);
  t.session.setActionHandler('previoustrack', null);
  t.tick();
  assert.ok(t.handlers.previoustrack && t.handlers.previoustrack !== pagePrev);
}

// Nothing before a video is loaded, nothing outside youtube.com.
{
  const t = run({videoData: {}});
  assert.strictEqual(t.session.metadata, null);
  const u = run({noPlayer: true});
  assert.strictEqual(u.session.metadata, null);
  const w = run({host: 'example.com'});
  assert.strictEqual(w.session.metadata, null);
  assert.strictEqual(w.window.__ttcNowPlaying, undefined);
}

console.log('now_playing_script_test: all tests passed');
