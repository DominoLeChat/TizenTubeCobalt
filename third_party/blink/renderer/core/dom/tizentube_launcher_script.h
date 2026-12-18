// Copyright 2026 The TizenTube Cobalt Authors. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_LAUNCHER_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_LAUNCHER_SCRIPT_H_

namespace blink {

// Recommendations for the system launcher: the Top Shelf carousel on Apple TV
// and a "TizenTube" channel on the Android TV home screen.
//
// When YouTube loads its home page (browse request "default",
// "FEwhat_to_watch" or "FEtopics"), the videos of its first shelves are
// collected, filtered, and handed to h5vcc.tizentube.SetLauncherRecommendations()
// as JSON:
//   {"v":1,"updated":<ms>,"items":[{"id","title","channel","duration",
//    "thumb","shelf","live"}]}
// An empty list tells the launcher to show the static Top Shelf image (Apple
// TV) or to empty the channel (Android TV).
//
// Content filter (applied before anything leaves the page, and failing
// closed: a video is only shown once it passed every check):
//  1. no Shorts, ads, playlists, channels or TizenTube's own tiles;
//  2. no tile that carries an age badge ("18+", "Age-restricted"...);
//  3. no title or channel name containing an adult keyword (several
//     languages, see ADULT_WORDS);
//  4. a player request with Restricted Mode locked on (sent with the app's
//     own identity when known, see tizentube_quality_badge_script.h) must answer
//     playabilityStatus "OK": age-restricted videos ("LOGIN_REQUIRED"),
//     flagged or sensitive ones ("CONTENT_CHECK_REQUIRED"), and anything that
//     Restricted Mode hides are dropped, as is any video whose check failed
//     (network error, bot check...). Results are cached in localStorage.
//
// The "Recommandations sur l'écran d'accueil" switch (configuration key
// "ttcLauncherRecommendations" in localStorage "ytaf-configuration", see
// tizentube_audio_settings_script.h) turns this off: an empty list is sent
// once, so the Top Shelf shows the app's static picture again and the Android
// TV channel is emptied, and the home page is no longer looked at.
//
// From the remote inspector: window.__ttcLauncher.state() shows the last run,
// window.__ttcLauncher.refresh() sends the last home page again,
// window.__ttcLauncher.clear() empties the launcher.
inline constexpr char kTizenTubeLauncherScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcLauncher) return;

  var HOME_BROWSE_IDS = ['default', 'FEwhat_to_watch', 'FEtopics'];
  var MAX_ITEMS = 12;          // sent to the launcher
  var MAX_CANDIDATES = 24;     // checked per run
  var CHECK_PARALLEL = 3;
  var MIN_SEND_INTERVAL_MS = 5 * 60 * 1000;
  var VERDICT_KEY = 'tizentube.launcher.verdicts';
  var OK_TTL_MS = 3 * 24 * 3600 * 1000;
  var BLOCK_TTL_MS = 30 * 24 * 3600 * 1000;
  var LOG = '[TizenTube launcher]';
  var CONFIG_KEY = 'ytaf-configuration';
  var ENABLED_KEY = 'ttcLauncherRecommendations';

  // Whole words (or word starts) matched case-insensitively, accents removed.
  var ADULT_WORDS = [
    'nsfw', '18\\+', '\\+18', 'xxx', 'porn', 'porno', 'pornographie',
    'pornografia', 'hentai', 'onlyfans', 'only fans', 'fansly', 'nude',
    'nudes', 'nudity', 'naked', 'nu integral', 'nue', 'nues', 'desnud',
    'nackt', 'erotic', 'erotique', 'erotica', 'erotico', 'erotik', 'sexy',
    'sex', 'sexe', 'sexo', 'sexual', 'sexuel', 'sexuelle', 'seins nus',
    'topless', 'strip tease', 'striptease', 'stripper', 'lingerie try',
    'try on haul', 'bikini try', 'camgirl', 'escort', 'fetish', 'fetiche',
    'bdsm', 'milf', 'twerk', 'gore', 'beheading', 'decapitation',
    'uncensored', 'non censure', 'sin censura', 'unzensiert',
    'adult only', 'adults only', 'adultes seulement', 'interdit aux mineurs',
    'age restricted', 'age-restricted'
  ];
  var adultRe = new RegExp('(^|[^a-z0-9])(' + ADULT_WORDS.join('|') +
                           ')(?![a-z])', 'i');

  var nativeParse = JSON.parse;
  var state = {
    lastHome: null, lastSentKey: '', lastSentAt: 0, running: false,
    pending: false, log: [], enabled: null
  };

  // On unless the user turned the switch off.
  function enabled() {
    try {
      var config = nativeParse(localStorage.getItem(CONFIG_KEY) || 'null');
      return !(config && config[ENABLED_KEY] === false);
    } catch (e) {
      return true;
    }
  }

  function note(msg) {
    state.log.push(new Date().toISOString().slice(11, 19) + ' ' + msg);
    if (state.log.length > 30) state.log.shift();
    try { console.info(LOG + ' ' + msg); } catch (e) {}
  }

  function bridge() {
    var b = window.h5vcc && window.h5vcc.tizentube;
    return b && typeof b.SetLauncherRecommendations === 'function' ? b : null;
  }

  function fold(s) {
    s = String(s || '');
    try { s = s.normalize('NFD').replace(/[̀-ͯ]/g, ''); } catch (e) {}
    return s.toLowerCase();
  }

  function text(t) {
    if (!t) return '';
    if (typeof t === 'string') return t;
    if (t.simpleText) return t.simpleText;
    if (t.content) return t.content;
    if (t.runs) return t.runs.map(function(r) { return r.text || ''; }).join('');
    return '';
  }

  // ---------------------------------------------------------------------
  // Home page parsing. Tiles come as tileRenderer (classic leanback) or
  // lockupViewModel (newer responses).
  function bestThumb(list) {
    if (!list || !list.length) return '';
    var best = list[0];
    for (var i = 1; i < list.length; i++) {
      if ((list[i].width || 0) > (best.width || 0)) best = list[i];
    }
    var url = best.url || '';
    if (url.indexOf('//') === 0) url = 'https:' + url;
    return url;
  }

  function hasAgeBadge(obj) {
    var s;
    try { s = JSON.stringify(obj); } catch (e) { return true; }
    return /AGE_RESTRICT|BADGE_STYLE_TYPE_AGE|"(18\+|\+18)"|age-restricted|réservée? aux adultes|restriction d'âge/i.test(s);
  }

  function fromTile(t) {
    if (!t || t.contentType !== 'TILE_CONTENT_TYPE_VIDEO') return null;
    var cmd = t.onSelectCommand || {};
    var we = cmd.watchEndpoint;
    if (!we || !we.videoId || cmd.reelWatchEndpoint || cmd.customAction) return null;
    if (we.playlistId && !t.contentId) return null;
    var md = (t.metadata && t.metadata.tileMetadataRenderer) || {};
    var lines = (md.lines || []).map(function(l) {
      var items = (l.lineRenderer && l.lineRenderer.items) || [];
      return items.map(function(it) {
        return text(it.lineItemRenderer && it.lineItemRenderer.text);
      }).filter(Boolean).join(' ');
    });
    var hdr = (t.header && t.header.tileHeaderRenderer) || {};
    var duration = '', live = false;
    (hdr.thumbnailOverlays || []).forEach(function(o) {
      var ts = o.thumbnailOverlayTimeStatusRenderer;
      if (ts) {
        duration = text(ts.text);
        if (ts.style === 'LIVE' || /live|direct/i.test(duration)) live = true;
      }
    });
    return {
      id: we.videoId,
      title: text(md.title),
      channel: lines[0] || '',
      duration: live ? '' : duration,
      thumb: bestThumb(hdr.thumbnail && hdr.thumbnail.thumbnails),
      live: live,
      raw: t
    };
  }

  function fromLockup(l) {
    if (!l || l.contentType !== 'LOCKUP_CONTENT_TYPE_VIDEO' || !l.contentId) return null;
    var cc = l.rendererContext && l.rendererContext.commandContext;
    var cmd = cc && cc.onTap && cc.onTap.innertubeCommand;
    if (cmd && (cmd.reelWatchEndpoint || cmd.customAction)) return null;
    var md = (l.metadata && l.metadata.lockupMetadataViewModel) || {};
    var rows = (md.metadata && md.metadata.contentMetadataViewModel &&
                md.metadata.contentMetadataViewModel.metadataRows) || [];
    var channel = '';
    if (rows[0] && rows[0].metadataParts && rows[0].metadataParts[0]) {
      channel = text(rows[0].metadataParts[0].text);
    }
    var img = l.contentImage && l.contentImage.thumbnailViewModel;
    var duration = '', live = false;
    try {
      (img.overlays || []).forEach(function(o) {
        var b = o.thumbnailOverlayBadgeViewModel;
        (b && b.thumbnailBadges || []).forEach(function(tb) {
          var v = tb.thumbnailBadgeViewModel;
          if (!v) return;
          if (v.badgeStyle === 'THUMBNAIL_OVERLAY_BADGE_STYLE_LIVE') live = true;
          else if (v.text) duration = v.text;
        });
      });
    } catch (e) {}
    return {
      id: l.contentId,
      title: text(md.title),
      channel: channel,
      duration: live ? '' : duration,
      thumb: bestThumb(img && img.image && img.image.sources),
      live: live,
      raw: l
    };
  }

  function shelvesOf(resp) {
    try {
      return resp.contents.tvBrowseRenderer.content.tvSurfaceContentRenderer
          .content.sectionListRenderer.contents || [];
    } catch (e) {
      return [];
    }
  }

  function collect(resp) {
    var out = [], seen = {};
    shelvesOf(resp).forEach(function(section) {
      var shelf = section && section.shelfRenderer;
      if (!shelf) return;
      var title = text(shelf.title) ||
          text(shelf.headerRenderer && shelf.headerRenderer.shelfHeaderRenderer &&
               shelf.headerRenderer.shelfHeaderRenderer.title);
      if (shelf.tvhtml5ShelfRendererType === 'TVHTML5_SHELF_RENDERER_TYPE_SHORTS') return;
      var items = (shelf.content && shelf.content.horizontalListRenderer &&
                   shelf.content.horizontalListRenderer.items) || [];
      items.forEach(function(it) {
        var v = it.tileRenderer ? fromTile(it.tileRenderer) :
                it.lockupViewModel ? fromLockup(it.lockupViewModel) : null;
        if (!v || seen[v.id] || !/^[A-Za-z0-9_-]{11}$/.test(v.id)) return;
        seen[v.id] = true;
        v.shelf = title;
        out.push(v);
      });
    });
    return out;
  }

  // Steps 2 and 3 of the filter (no network).
  function passesLocalFilter(v) {
    if (!v.title || !v.thumb) return false;
    if (hasAgeBadge(v.raw)) return false;
    if (adultRe.test(fold(v.title)) || adultRe.test(fold(v.channel))) return false;
    return true;
  }

  // ---------------------------------------------------------------------
  // Step 4: anonymous player check with Restricted Mode locked on.
  function loadVerdicts() {
    try { return nativeParse(localStorage.getItem(VERDICT_KEY) || '{}') || {}; }
    catch (e) { return {}; }
  }
  function saveVerdicts(v) {
    var now = Date.now(), keep = {}, n = 0;
    Object.keys(v).sort(function(a, b) { return v[b][1] - v[a][1]; })
        .forEach(function(k) {
          var ttl = v[k][0] ? OK_TTL_MS : BLOCK_TTL_MS;
          if (n < 400 && now - v[k][1] < ttl) { keep[k] = v[k]; n++; }
        });
    try { localStorage.setItem(VERDICT_KEY, JSON.stringify(keep)); } catch (e) {}
  }

  function cfg(name) {
    try {
      if (window.ytcfg && window.ytcfg.get) {
        var v = window.ytcfg.get(name);
        if (v) return v;
      }
    } catch (e) {}
    try { return window.yt && window.yt.config_ && window.yt.config_[name]; }
    catch (e) { return undefined; }
  }

  // Returns a promise of true (safe), false (blocked) or null (unknown).
  function checkVideo(id) {
    var ctx = cfg('INNERTUBE_CONTEXT');
    var client = {
      clientName: (ctx && ctx.client && ctx.client.clientName) || 'TVHTML5',
      clientVersion: (ctx && ctx.client && ctx.client.clientVersion) ||
          cfg('INNERTUBE_CLIENT_VERSION') || '7.20251201.08.00',
      hl: (ctx && ctx.client && ctx.client.hl) || 'fr',
      gl: (ctx && ctx.client && ctx.client.gl) || 'FR'
    };
    var body = {
      context: { client: client, user: { lockedSafetyMode: true } },
      videoId: id,
      racyCheckOk: false,
      contentCheckOk: false
    };
    var key = cfg('INNERTUBE_API_KEY');
    var url = 'https://www.youtube.com/youtubei/v1/player?prettyPrint=false' +
              (key ? '&key=' + encodeURIComponent(key) : '');
    // Anonymous requests now only get "confirm you're not a bot": when the
    // quality badge script has seen the app's own request, go through it
    // (the app's headers and context, Restricted Mode still locked on).
    var yt = window.__ttcYoutubeRequest;
    var sent;
    if (yt && yt.ready()) {
      var ctxApp = yt.context();
      ctxApp.user = Object.assign({}, ctxApp.user || {}, { lockedSafetyMode: true });
      body.context = ctxApp;
      sent = yt.post('player', body);
    } else {
      sent = fetch(url, {
        method: 'POST',
        credentials: 'omit',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body)
      });
    }
    return sent.then(function(r) {
      if (!r.ok) return null;
      return r.text().then(function(t) { return verdictOf(nativeParse(t), id); });
    }).catch(function() { return null; });
  }

  function verdictOf(resp, id) {
    var ps = resp && resp.playabilityStatus;
    if (!ps || !ps.status) return null;
    if (resp.videoDetails && resp.videoDetails.videoId &&
        resp.videoDetails.videoId !== id) return null;
    var mf = resp.microformat && resp.microformat.playerMicroformatRenderer;
    if (mf && mf.isFamilySafe === false) return false;
    if (ps.status === 'OK') return true;
    if (ps.status === 'CONTENT_CHECK_REQUIRED' || ps.status === 'AGE_CHECK_REQUIRED' ||
        ps.status === 'AGE_VERIFICATION_REQUIRED') return false;
    var why = fold(text(ps.reason) + ' ' + JSON.stringify(ps.errorScreen || {}));
    if (/\bage\b|\bâge\b|edad|alter|adult|inappropri|restricted mode|mode restreint|offensive|sensitive|sensible/.test(why)) {
      return false;
    }
    // Bot check, private or removed video, network trouble...: unknown,
    // which the caller treats as "not shown".
    return null;
  }

  function checkAll(list) {
    var verdicts = loadVerdicts(), now = Date.now();
    var results = {}, queue = [];
    list.forEach(function(v) {
      var c = verdicts[v.id];
      if (c && now - c[1] < (c[0] ? OK_TTL_MS : BLOCK_TTL_MS)) results[v.id] = !!c[0];
      else queue.push(v.id);
    });
    function worker() {
      var id = queue.shift();
      if (!id) return Promise.resolve();
      return checkVideo(id).then(function(ok) {
        results[id] = ok;
        if (ok !== null) verdicts[id] = [ok ? 1 : 0, Date.now()];
        return worker();
      });
    }
    var workers = [];
    for (var i = 0; i < CHECK_PARALLEL; i++) workers.push(worker());
    return Promise.all(workers).then(function() {
      saveVerdicts(verdicts);
      return results;
    });
  }

  // Wide 16:9 picture for the launcher: maxresdefault (1280x720) when the
  // video has one, else hq720, else the tile's own thumbnail. A missing
  // picture comes back as a 120x90 placeholder.
  function probe(url) {
    return new Promise(function(resolve) {
      var img = new Image();
      var timer = setTimeout(function() { resolve(false); }, 8000);
      img.onload = function() { clearTimeout(timer); resolve(img.naturalWidth >= 1000); };
      img.onerror = function() { clearTimeout(timer); resolve(false); };
      img.src = url;
    });
  }
  function pickThumb(v) {
    var base = 'https://i.ytimg.com/vi/' + v.id + '/';
    return probe(base + 'maxresdefault.jpg').then(function(ok) {
      if (ok) return base + 'maxresdefault.jpg';
      return probe(base + 'hq720.jpg').then(function(ok2) {
        return ok2 ? base + 'hq720.jpg' : v.thumb;
      });
    }).then(function(url) { v.thumb = url; return v; });
  }

  // ---------------------------------------------------------------------
  // Returns whether the list reached the launcher (or already had).
  function send(items, force) {
    var b = bridge();
    if (!b) return false;
    var key = items.map(function(v) { return v.id; }).join(',');
    var now = Date.now();
    if (!force && key === state.lastSentKey &&
        now - state.lastSentAt < MIN_SEND_INTERVAL_MS) return true;
    var payload = {
      v: 1,
      updated: now,
      items: items.map(function(v) {
        return { id: v.id, title: v.title, channel: v.channel,
                 duration: v.duration, thumb: v.thumb, shelf: v.shelf || '',
                 live: !!v.live };
      })
    };
    try {
      b.SetLauncherRecommendations(JSON.stringify(payload));
      state.lastSentKey = key;
      state.lastSentAt = now;
      note('sent ' + items.length + ' video(s) to the launcher');
      return true;
    } catch (e) {
      note('SetLauncherRecommendations failed: ' + e);
      return false;
    }
  }

  // Follows the switch: off empties the launcher right away, back on sends
  // the last home page again.
  function syncEnabled() {
    var on = enabled();
    if (on === state.enabled) return on;
    var first = state.enabled === null;
    state.enabled = on;
    if (!on) {
      // Tried again later when the bridge isn't there yet.
      if (send([], true)) note('home screen recommendations turned off');
      else state.enabled = first ? null : true;
    } else if (!first) {
      note('home screen recommendations turned on');
      if (state.lastHome) process(state.lastHome, true);
    }
    return on;
  }

  function process(resp, force) {
    state.lastHome = resp;
    if (!syncEnabled()) return;
    if (state.running) { state.pending = true; return; }
    var all = collect(resp);
    if (!all.length) return;
    var local = all.filter(passesLocalFilter);
    var candidates = local.slice(0, MAX_CANDIDATES);
    state.running = true;
    checkAll(candidates).then(function(results) {
      var kept = candidates.filter(function(v) { return results[v.id] === true; });
      var blocked = candidates.filter(function(v) { return results[v.id] === false; }).length;
      var unknown = candidates.length - kept.length - blocked;
      note(all.length + ' video(s) on the home page, ' +
           (all.length - local.length) + ' removed by the badge/keyword filter, ' +
           blocked + ' blocked by the player check, ' + unknown + ' unknown, ' +
           kept.length + ' kept');
      return Promise.all(kept.slice(0, MAX_ITEMS).map(pickThumb)).then(function(list) {
        // Turned off while the checks ran.
        if (!enabled()) return;
        send(list, force);
      });
    }).catch(function(e) {
      note('error: ' + e);
    }).then(function() {
      state.running = false;
      if (state.pending) {
        state.pending = false;
        process(state.lastHome, false);
      }
    });
  }

  function isHomeRequest(body) {
    if (typeof body !== 'string' || body.indexOf('browseId') < 0) return false;
    var m = /"browseId"\s*:\s*"([^"]+)"/.exec(body);
    return !!m && HOME_BROWSE_IDS.indexOf(m[1]) >= 0 &&
           body.indexOf('"continuation"') < 0;
  }

  function handleText(t) {
    var resp;
    try { resp = nativeParse(t); } catch (e) { return; }
    if (resp && shelvesOf(resp).length) {
      // Let the page render first.
      setTimeout(function() { process(resp, false); }, 4000);
    }
  }

  // XMLHttpRequest.
  try {
    var XHR = window.XMLHttpRequest && window.XMLHttpRequest.prototype;
    if (XHR) {
      var origOpen = XHR.open, origSend = XHR.send;
      XHR.open = function(method, url) {
        this.__ttcBrowse = typeof url === 'string' && url.indexOf('/youtubei/v1/browse') >= 0;
        return origOpen.apply(this, arguments);
      };
      XHR.send = function(body) {
        if (this.__ttcBrowse && isHomeRequest(body)) {
          var xhr = this;
          xhr.addEventListener('load', function() {
            try {
              if (xhr.status !== 200) return;
              if (xhr.responseType === 'json') {
                if (xhr.response && shelvesOf(xhr.response).length) {
                  var copy = nativeParse(JSON.stringify(xhr.response));
                  setTimeout(function() { process(copy, false); }, 4000);
                }
              } else if (!xhr.responseType || xhr.responseType === 'text') {
                handleText(xhr.responseText);
              }
            } catch (e) {}
          });
        }
        return origSend.apply(this, arguments);
      };
    }
  } catch (e) {}

  // fetch().
  try {
    var origFetch = window.fetch;
    if (origFetch) {
      window.fetch = function(input, init) {
        var p = origFetch.apply(this, arguments);
        try {
          var url = typeof input === 'string' ? input : (input && input.url) || '';
          var body = init && init.body;
          if (url.indexOf('/youtubei/v1/browse') >= 0 && isHomeRequest(body)) {
            p.then(function(r) {
              if (r && r.ok) r.clone().text().then(handleText, function() {});
            }, function() {});
          }
        } catch (e) {}
        return p;
      };
    }
  } catch (e) {}

  syncEnabled();
  if (typeof window.setInterval === 'function') setInterval(syncEnabled, 2000);

  window.__ttcLauncher = {
    state: function() {
      return { lastSentAt: state.lastSentAt ? new Date(state.lastSentAt).toISOString() : null,
               lastSent: state.lastSentKey, log: state.log.slice() };
    },
    refresh: function() { if (state.lastHome) process(state.lastHome, true); },
    clear: function() { send([], true); },
    // For tests.
    _collect: collect,
    _passesLocalFilter: passesLocalFilter,
    _verdictOf: verdictOf,
    _isHomeRequest: isHomeRequest,
    _syncEnabled: syncEnabled
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_LAUNCHER_SCRIPT_H_
