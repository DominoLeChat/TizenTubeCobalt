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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_QUALITY_BADGE_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_QUALITY_BADGE_SCRIPT_H_

namespace blink {

// "4K" / "8K" / "HDR" badges on video thumbnails, like the ones YouTube used
// to show next to its search results. Same script on Android TV and Apple TV.
//
// YouTube's TV pages no longer say which videos exist in 4K, so the script
// asks: every second it looks for the thumbnails on screen (an <img> or an
// inline background-image from i.ytimg.com/vi/<id>/, or a DeArrow thumbnail),
// and for each video it doesn't know yet it makes a player request, with the
// headers and context of the app's own latest youtubei request (an anonymous
// request only gets "confirm you're not a bot"), and reads the formats:
//   - "8K" when a format reaches 4320p, "4K" when one reaches 2160p (the
//     quality label, or 3840 pixels on the long side);
//   - "HDR" when a format is HDR (PQ or HLG).
// Answers are cached in localStorage (4K videos for 60 days, the others for 2
// days, since a new upload gets its 4K formats once YouTube has processed
// them). At most 2 requests run at a time, 1 while a video plays, and the
// script backs off after repeated failures (network trouble, bot check).
// Player answers that the app fetches itself (previews, playback) are read
// too, at no cost.
//
// The badge goes at the end of the tile's metadata line, after the views and
// the date, as small grey boxes like YouTube's former badges; tiles without a
// metadata line get it in the thumbnail's bottom left corner. On YouTube's TV
// pages, only the thumbnails of tiles (ytlr-tile-renderer) get a badge: never
// the big picture of the "up next" screen at the end of a video.
//
// Turned off with the configuration key "ttcQualityBadge" = false in
// localStorage "ytaf-configuration" (the TizenTube userscript's settings), or
// from the remote inspector: window.__ttcQualityBadge.setEnabled(false).
// window.__ttcQualityBadge.state() shows the cache and the queue.
//
// Runs in the main world and only builds DOM nodes (no innerHTML), so neither
// YouTube's CSP nor its Trusted Types policy is an issue.
inline constexpr char kTizenTubeQualityBadgeScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcQualityBadge) return;

  var CACHE_KEY = 'tizentube.qualitybadge';
  var CONFIG_KEY = 'ytaf-configuration';
  var ENABLED_KEY = 'ttcQualityBadge';
  var HIT_TTL_MS = 60 * 24 * 3600 * 1000;
  var MISS_TTL_MS = 2 * 24 * 3600 * 1000;
  var RETRY_MS = 10 * 60 * 1000;
  var BACKOFF_MS = 15 * 60 * 1000;
  var MAX_FAILS = 5;
  var MAX_CACHE = 3000;
  var SCAN_MS = 1000;
  var Q_4K = 1, Q_HDR = 2, Q_8K = 4;
  var BADGE_CLASS = 'ttc-quality-badge';
  var LOG = '[TizenTube 4K]';

  var nativeParse = JSON.parse;
  var nativeStringify = JSON.stringify;
  var cache = loadCache();
  var queue = [], queued = {}, inflight = {}, retryAt = {};
  var running = 0, fails = 0, pausedUntil = 0, saveTimer = 0;
  var stats = { requests: 0, failures: 0, learned: 0 };
  var ownFetch = window.fetch;

  // ---------------------------------------------------------------------
  // Settings and cache.
  function enabled() {
    try {
      var c = nativeParse(localStorage.getItem(CONFIG_KEY) || '{}') || {};
      return c[ENABLED_KEY] !== false;
    } catch (e) {
      return true;
    }
  }
  function setEnabled(on) {
    try {
      var c = nativeParse(localStorage.getItem(CONFIG_KEY) || '{}') || {};
      c[ENABLED_KEY] = !!on;
      localStorage.setItem(CONFIG_KEY, nativeStringify(c));
    } catch (e) {}
    if (!on) removeAll();
  }

  function loadCache() {
    try { return nativeParse(localStorage.getItem(CACHE_KEY) || '{}') || {}; }
    catch (e) { return {}; }
  }
  function fresh(entry, now) {
    return entry && now - entry[1] < (entry[0] & (Q_4K | Q_8K) ? HIT_TTL_MS : MISS_TTL_MS);
  }
  function saveSoon() {
    if (!saveTimer) saveTimer = setTimeout(save, 3000);
  }
  function save() {
    if (saveTimer) clearTimeout(saveTimer);
    saveTimer = 0;
    var now = Date.now(), keep = {}, n = 0;
    Object.keys(cache).sort(function(a, b) { return cache[b][1] - cache[a][1]; })
        .forEach(function(k) {
          if (n < MAX_CACHE && fresh(cache[k], now)) { keep[k] = cache[k]; n++; }
        });
    cache = keep;
    try { localStorage.setItem(CACHE_KEY, nativeStringify(keep)); } catch (e) {}
  }
  window.addEventListener('pagehide', function() { if (saveTimer) save(); });

  // ---------------------------------------------------------------------
  // Player request.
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

  // Quality flags of a player response, or null when it says nothing (bot
  // check, network error, private video...).
  function qualityOf(resp, id) {
    if (!resp || typeof resp !== 'object') return null;
    if (resp.videoDetails && resp.videoDetails.videoId &&
        resp.videoDetails.videoId !== id) return null;
    var sd = resp.streamingData;
    var formats = sd ? (sd.adaptiveFormats || []).concat(sd.formats || []) : [];
    if (!formats.length) {
      var ps = resp.playabilityStatus;
      // Unplayable for good (removed, private...): nothing to show.
      if (ps && ps.status && ps.status !== 'OK' &&
          ps.status !== 'LOGIN_REQUIRED') return 0;
      return null;
    }
    var q = 0;
    formats.forEach(function(f) {
      if (!f || (f.mimeType && f.mimeType.indexOf('video/') !== 0)) return;
      var w = f.width || 0, h = f.height || 0;
      var m = /^(\d+)p/.exec(f.qualityLabel || '');
      var label = m ? parseInt(m[1], 10) : 0;
      var long = Math.max(w, h), p = Math.max(label, Math.min(w, h));
      if (p >= 4320 || long >= 7680) q |= Q_8K | Q_4K;
      else if (p >= 2160 || long >= 3840) q |= Q_4K;
      var ci = f.colorInfo || {};
      if (/HDR/.test(f.qualityLabel || '') ||
          ci.transferCharacteristics === 'COLOR_TRANSFER_CHARACTERISTICS_SMPTEST2084' ||
          ci.transferCharacteristics === 'COLOR_TRANSFER_CHARACTERISTICS_ARIB_STD_B67') {
        q |= Q_HDR;
      }
    });
    return q;
  }

  // The app's own InnerTube identity: an anonymous player request only gets
  // "confirm you're not a bot", so ours copy the headers (account token,
  // visitor id, client version...) and the context of the app's latest
  // youtubei request. Nothing is stored: they live in this page only and go
  // to www.youtube.com only.
  var app = { headers: null, context: null, at: 0 };
  var HEADER_RE = /^(authorization|x-goog-|x-youtube-)/i;
  function noteAppRequest(url, headers, body) {
    if (typeof url !== 'string' || url.indexOf('/youtubei/v1/') < 0) return;
    var h = {}, n = 0;
    Object.keys(headers || {}).forEach(function(k) {
      if (HEADER_RE.test(k)) { h[k] = headers[k]; n++; }
    });
    if (!n) return;
    app.headers = h;
    app.at = Date.now();
    if (typeof body === 'string' && body.indexOf('"context"') >= 0) {
      try {
        var b = nativeParse(body);
        if (b && b.context && b.context.client) app.context = b.context;
      } catch (e) {}
    }
  }
  function appHeaders() {
    var h = { 'Content-Type': 'application/json' };
    Object.keys(app.headers || {}).forEach(function(k) {
      var v = app.headers[k];
      // A timestamp, in seconds or milliseconds like the original.
      if (/^x-goog-request-time$/i.test(k) && /^\d+$/.test(v)) {
        v = String(v.length <= 10 ? Math.floor(Date.now() / 1000) : Date.now());
      }
      h[k] = v;
    });
    return h;
  }
  function appContext() {
    if (app.context) return nativeParse(nativeStringify(app.context));
    var ctx = cfg('INNERTUBE_CONTEXT');
    return ctx ? nativeParse(nativeStringify(ctx)) : { client: {
      clientName: 'TVHTML5',
      clientVersion: cfg('INNERTUBE_CLIENT_VERSION') || '7.20251201.08.00',
      hl: 'fr', gl: 'FR' } };
  }
  function appReady() { return !!app.headers; }

  // POSTs to /youtubei/v1/<endpoint> as the app would. Shared with the
  // launcher script (window.__ttcYoutubeRequest).
  function youtubei(endpoint, body) {
    var key = cfg('INNERTUBE_API_KEY');
    var url = 'https://www.youtube.com/youtubei/v1/' + endpoint + '?prettyPrint=false' +
              (key ? '&key=' + encodeURIComponent(key) : '');
    return ownFetch.call(window, url, {
      method: 'POST',
      credentials: 'include',
      headers: appHeaders(),
      body: nativeStringify(body)
    });
  }

  function request(id) {
    var body = {
      context: appContext(),
      videoId: id,
      racyCheckOk: true,
      contentCheckOk: true
    };
    stats.requests++;
    return youtubei('player', body).then(function(r) {
      if (!r.ok) return null;
      return r.text().then(function(t) { return qualityOf(nativeParse(t), id); });
    }).catch(function() { return null; });
  }

  function playing() {
    var v = document.querySelector('video');
    return !!v && !v.paused && !v.ended && v.readyState > 2;
  }

  function pump() {
    var limit = playing() ? 1 : 2;
    if (!appReady()) return;
    while (running < limit && queue.length && Date.now() >= pausedUntil) {
      var id = queue.pop();  // most recently seen first
      delete queued[id];
      inflight[id] = true;
      running++;
      request(id).then(done.bind(null, id), done.bind(null, id, null));
    }
  }

  function done(id, q) {
    running--;
    delete inflight[id];
    if (q === null || q === undefined) {
      stats.failures++;
      retryAt[id] = Date.now() + RETRY_MS;
      if (++fails >= MAX_FAILS) {
        pausedUntil = Date.now() + BACKOFF_MS;
        fails = 0;
        try { console.info(LOG + ' too many failures, pausing 15 min'); } catch (e) {}
      }
    } else {
      fails = 0;
      cache[id] = [q, Date.now()];
      saveSoon();
      scan();
    }
    pump();
  }

  // ---------------------------------------------------------------------
  // Thumbnails on screen.
  var ID_RES = [
    /\/vi(?:_webp)?\/([A-Za-z0-9_-]{11})\//,
    /[?&]videoID=([A-Za-z0-9_-]{11})/
  ];
  function idOf(url) {
    if (!url) return null;
    for (var i = 0; i < ID_RES.length; i++) {
      var m = ID_RES[i].exec(url);
      if (m) return m[1];
    }
    return null;
  }

  // Whether el is part of YouTube's TV page (its ytlr-* elements).
  function inLeanback(el) {
    for (var n = el; n && n.tagName; n = n.parentElement) {
      if (n.tagName.indexOf('YTLR-') === 0) return true;
    }
    return false;
  }

  // The thumbnail elements and their video ids.
  function thumbnails() {
    var out = [];
    var nodes = document.querySelectorAll(
        'img[src*="/vi/"], img[src*="/vi_webp/"], img[src*="videoID="],' +
        '[style*="/vi/"], [style*="/vi_webp/"], [style*="videoID="]');
    // Tiles are at most about a third of the screen wide; anything bigger is
    // a picture (player background, "up next" video, banner), not a tile.
    var maxW = (window.innerWidth || 1920) * 0.4;
    for (var i = 0; i < nodes.length; i++) {
      var el = nodes[i];
      var url = el.tagName === 'IMG' ? el.getAttribute('src') :
          (el.style && el.style.backgroundImage) || '';
      var id = idOf(url);
      if (!id) continue;
      var host = el.tagName === 'IMG' ? el.parentElement : el;
      if (!host || host.closest('.ytaf-ui-container')) continue;
      // YouTube's own TV pages: only the thumbnails of video tiles. The big
      // pictures (the "up next" video at the end of a video, channel banners)
      // are not tiles, and a badge in their corner ends up large in the
      // middle of the screen.
      if (!host.closest('ytlr-tile-renderer') && inLeanback(host)) continue;
      var w = host.offsetWidth;
      // Hidden, or a full screen picture (player background, end screen).
      if (!w || w > maxW || w < 120) continue;
      out.push({ host: host, id: id, width: w });
    }
    return out;
  }

  function label(q) {
    var parts = [];
    if (q & Q_8K) parts.push('8K');
    else if (q & Q_4K) parts.push('4K');
    if (q & Q_HDR) parts.push('HDR');
    return parts.join(' ');
  }

  function badgeOf(host) {
    for (var c = host.lastElementChild; c; c = c.previousElementSibling) {
      if (c.classList && c.classList.contains(BADGE_CLASS)) return c;
    }
    return null;
  }

  // The last text of the tile's metadata ("12 k vues • il y a 2 jours"), the
  // badge goes right after it, like YouTube's old "4K" badge.
  function metadataAnchor(host) {
    var tile = host.closest && host.closest('ytlr-tile-renderer');
    if (!tile) return null;
    var meta = tile.querySelector('ytlr-tile-metadata-renderer');
    if (!meta) return null;
    var nodes = meta.querySelectorAll('yt-formatted-string, span');
    for (var i = nodes.length - 1; i >= 0; i--) {
      var n = nodes[i];
      if (n.closest('.' + BADGE_CLASS)) continue;
      if (n.querySelector('yt-formatted-string, span')) continue;
      if (/\S/.test(n.textContent || '') && n.offsetWidth) return n;
    }
    return null;
  }

  function inlineBadge(tile, anchor, text) {
    var b = tile.querySelector('.' + BADGE_CLASS);
    if (b && b.previousElementSibling !== anchor) {
      b.remove();
      b = null;
    }
    if (!text) {
      if (b) b.remove();
      return;
    }
    if (!b) {
      b = document.createElement('span');
      b.className = BADGE_CLASS;
      b.style.whiteSpace = 'nowrap';
      b.style.pointerEvents = 'none';
      anchor.insertAdjacentElement('afterend', b);
    }
    if (b.__ttcLabel === text) return;
    b.__ttcLabel = text;
    while (b.firstChild) b.removeChild(b.firstChild);
    text.split(' ').forEach(function(part) {
      // Grey box with light text, like YouTube's former simple badges.
      var p = document.createElement('span');
      var s = p.style;
      s.display = 'inline-block';
      s.marginLeft = '0.5em';
      s.padding = '0 0.3em';
      s.borderRadius = '0.15em';
      s.background = 'rgba(255, 255, 255, 0.15)';
      s.color = 'rgba(255, 255, 255, 0.85)';
      s.fontSize = '0.85em';
      s.fontWeight = '500';
      s.lineHeight = '1.35';
      s.letterSpacing = '0.02em';
      s.verticalAlign = '0.08em';
      p.textContent = part;
      b.appendChild(p);
    });
  }

  function show(host, text, width) {
    var anchor = metadataAnchor(host);
    if (anchor) {
      var old = badgeOf(host);
      if (old) old.remove();
      inlineBadge(host.closest('ytlr-tile-renderer'), anchor, text);
      return;
    }
    // No metadata line (other layouts): bottom left corner of the thumbnail.
    var b = badgeOf(host);
    if (!text) {
      if (b) b.remove();
      return;
    }
    var size = Math.max(14, Math.round(width * 0.045));
    if (!b) {
      b = document.createElement('div');
      b.className = BADGE_CLASS;
      var s = b.style;
      s.position = 'absolute';
      s.left = '0.45em';
      s.bottom = '0.45em';
      s.zIndex = '2';
      s.padding = '0.12em 0.36em';
      s.borderRadius = '0.22em';
      s.background = 'rgba(0, 0, 0, 0.8)';
      s.color = '#fff';
      s.fontFamily = 'Roboto, "YouTube Noto", Arial, sans-serif';
      s.fontWeight = '500';
      s.lineHeight = '1.2';
      s.letterSpacing = '0.02em';
      s.pointerEvents = 'none';
      s.whiteSpace = 'nowrap';
      if (getComputedStyle(host).position === 'static') {
        host.style.position = 'relative';
      }
      host.appendChild(b);
    }
    if (b.textContent !== text) b.textContent = text;
    if (b.__ttcSize !== size) {
      b.style.fontSize = size + 'px';
      b.__ttcSize = size;
    }
  }

  function removeAll() {
    var list = document.querySelectorAll('.' + BADGE_CLASS);
    for (var i = 0; i < list.length; i++) list[i].remove();
  }

  function scan() {
    if (!document.body) return;
    if (!enabled()) return;
    var now = Date.now();
    thumbnails().forEach(function(t) {
      var entry = cache[t.id];
      if (entry) {
        // Recycled tiles: the badge follows the thumbnail's current video.
        show(t.host, label(entry[0]), t.width);
        if (fresh(entry, now)) return;
      } else {
        show(t.host, '', t.width);
      }
      if (queued[t.id] || inflight[t.id] || (retryAt[t.id] && now < retryAt[t.id])) return;
      queued[t.id] = true;
      queue.push(t.id);
    });
    if (queue.length > 60) {
      queue.splice(0, queue.length - 60).forEach(function(id) { delete queued[id]; });
    }
    pump();
  }

  // ---------------------------------------------------------------------
  // The app's own player requests (previews, playback): their answers are
  // read for free, without any request of ours.
  function learn(text) {
    var resp;
    try { resp = typeof text === 'string' ? nativeParse(text) : text; } catch (e) { return; }
    var id = resp && resp.videoDetails && resp.videoDetails.videoId;
    if (!id || !/^[A-Za-z0-9_-]{11}$/.test(id)) return;
    var q = qualityOf(resp, id);
    if (q === null || q === undefined) return;
    stats.learned++;
    cache[id] = [q, Date.now()];
    saveSoon();
  }
  function isPlayerUrl(url) {
    return typeof url === 'string' && url.indexOf('/youtubei/v1/player') >= 0;
  }
  try {
    var XHR = window.XMLHttpRequest && window.XMLHttpRequest.prototype;
    if (XHR) {
      var origOpen = XHR.open, origSetHeader = XHR.setRequestHeader, origSend = XHR.send;
      XHR.setRequestHeader = function(k, v) {
        if (this.__ttcYtUrl) this.__ttcYtHeaders[k] = v;
        return origSetHeader.apply(this, arguments);
      };
      XHR.send = function(body) {
        if (this.__ttcYtUrl) {
          try { noteAppRequest(this.__ttcYtUrl, this.__ttcYtHeaders, body); } catch (e) {}
        }
        return origSend.apply(this, arguments);
      };
      XHR.open = function(method, url) {
        url = String(url);
        this.__ttcYtUrl = url.indexOf('/youtubei/v1/') >= 0 ? url : '';
        this.__ttcYtHeaders = {};
        if (isPlayerUrl(url) && !this.__ttcQualityHooked) {
          this.__ttcQualityHooked = true;
          var xhr = this;
          xhr.addEventListener('load', function() {
            try {
              if (xhr.status !== 200) return;
              if (xhr.responseType === 'json') learn(xhr.response);
              else if (!xhr.responseType || xhr.responseType === 'text') learn(xhr.responseText);
            } catch (e) {}
          });
        }
        return origOpen.apply(this, arguments);
      };
    }
  } catch (e) {}
  try {
    var origFetch = window.fetch;
    if (origFetch) {
      window.fetch = function(input, init) {
        var p = origFetch.apply(this, arguments);
        try {
          var url = typeof input === 'string' ? input : (input && input.url) || '';
          if (url.indexOf('/youtubei/v1/') >= 0 && init && init.headers) {
            var hs = {};
            if (typeof Headers !== 'undefined' && init.headers instanceof Headers) {
              init.headers.forEach(function(v, k) { hs[k] = v; });
            } else {
              Object.keys(init.headers).forEach(function(k) { hs[k] = init.headers[k]; });
            }
            noteAppRequest(url, hs, init.body);
          }
          if (isPlayerUrl(url)) {
            p.then(function(r) {
              if (r && r.ok) r.clone().text().then(learn, function() {});
            }, function() {});
          }
        } catch (e) {}
        return p;
      };
    }
  } catch (e) {}

  setInterval(function() {
    try { scan(); } catch (e) {}
  }, SCAN_MS);

  window.__ttcYoutubeRequest = { ready: appReady, post: youtubei, context: appContext };

  window.__ttcQualityBadge = {
    setEnabled: setEnabled,
    state: function() {
      var hits = 0;
      Object.keys(cache).forEach(function(k) { if (cache[k][0] & Q_4K) hits++; });
      return { enabled: enabled(), cached: Object.keys(cache).length, uhd: hits,
               queued: queue.length, running: running,
               pausedUntil: pausedUntil ? new Date(pausedUntil).toISOString() : null,
               requests: stats.requests, failures: stats.failures,
               learned: stats.learned,
               appIdentity: app.at ? new Date(app.at).toISOString() : null };
    },
    clearCache: function() {
      cache = {};
      try { localStorage.removeItem(CACHE_KEY); } catch (e) {}
      removeAll();
    },
    // For tests.
    _qualityOf: qualityOf,
    _idOf: idOf,
    _label: label,
    _scan: scan
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_QUALITY_BADGE_SCRIPT_H_
