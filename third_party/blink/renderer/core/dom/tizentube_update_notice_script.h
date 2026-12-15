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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_UPDATE_NOTICE_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_UPDATE_NOTICE_SCRIPT_H_

namespace blink {

// "New version available" notice for Apple TV, where the app cannot install
// updates: they are sideloaded (ATVLoadly, or installer-apple-tv.sh on a Mac).
// So it only tells the user, it never downloads anything.
//
// A minute after startup, then every 6 hours while the app runs (and when the
// TizenTube userscript checks for updates, see the updater glue in
// document.cc), it asks GitHub for the latest release of
// DominoLeChat/TizenTubeCobalt (at most once every 30 minutes). When that
// release is newer than h5vcc.tizentube.GetVersion() (the version the app was
// built as, cobalt/build/tizentube_version.gni) and already has the Apple TV
// app (TizenTube-Cobalt-tvOS.ipa, which the CI adds some time after the
// Android APK), a banner shows for 15 seconds in the top right corner. It
// waits while a video plays, and shows at most once a day per version.
// Pre-releases are never announced (/releases/latest skips them).
//
// From the remote inspector: window.__ttcUpdateNotice.state() shows what it
// knows, window.__ttcUpdateNotice.checkNow() checks at once and
// window.__ttcUpdateNotice.preview() shows the banner.
//
// Runs in the main world and only builds DOM nodes (no innerHTML), so neither
// YouTube's CSP nor its Trusted Types policy is an issue; api.github.com is
// allowed in content_security_policy.cc.
inline constexpr char kTizenTubeUpdateNoticeScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcUpdateNotice) return;

  // Keep in sync with kTizenTubeReleaseRepo in document.cc.
  var LATEST_RELEASE_API =
      'https://api.github.com/repos/DominoLeChat/TizenTubeCobalt/releases/latest';
  var IPA_NAME = 'TizenTube-Cobalt-tvOS.ipa';
  var STATE_KEY = 'tizentube.updatenotice';
  var FIRST_CHECK_MS = 60 * 1000;
  var PERIODIC_CHECK_MS = 6 * 3600 * 1000;
  var MIN_CHECK_INTERVAL_MS = 30 * 60 * 1000;
  var REMIND_AFTER_MS = 24 * 3600 * 1000;
  var BUSY_RETRY_MS = 60 * 1000;
  var SHOW_MS = 15 * 1000;
  var BANNER_ID = 'ttc-update-notice';
  var LOG = '[TizenTube update]';

  var nativeFetch = window.fetch;
  var nativeParse = JSON.parse;
  var nativeStringify = JSON.stringify;
  var startedAt = Date.now();
  var state = load();
  var inflight = false;
  var pending = null;
  var retryTimer = 0;
  var hideTimer = 0;

  // ---------------------------------------------------------------------
  // Versions.
  function parseVersion(v) {
    var m = /^v?(\d{1,4})\.(\d{1,4})\.(\d{1,4})$/.exec(String(v || '').trim());
    return m ? [+m[1], +m[2], +m[3]] : null;
  }

  // True when `candidate` is a strictly newer X.Y.Z than `current`; anything
  // that is not X.Y.Z is never newer (same rule as the Android updater).
  function isNewer(candidate, current) {
    var a = parseVersion(candidate), b = parseVersion(current);
    if (!a || !b) return false;
    for (var i = 0; i < 3; i++) {
      if (a[i] !== b[i]) return a[i] > b[i];
    }
    return false;
  }

  function installedVersion() {
    try {
      return String(window.h5vcc.tizentube.GetVersion() || '');
    } catch (e) {
      return '';
    }
  }

  // ---------------------------------------------------------------------
  // Saved state: last check, latest release seen, last banner shown.
  function load() {
    try {
      var s = nativeParse(localStorage.getItem(STATE_KEY) || '{}');
      return s && typeof s === 'object' ? s : {};
    } catch (e) {
      return {};
    }
  }

  function save() {
    try {
      localStorage.setItem(STATE_KEY, nativeStringify(state));
    } catch (e) {}
  }

  // ---------------------------------------------------------------------
  // GitHub.
  function check(force) {
    var now = Date.now();
    if (inflight) return Promise.resolve(false);
    var last = +state.lastCheck || 0;
    if (!force && now - last >= 0 && now - last < MIN_CHECK_INTERVAL_MS) {
      consider();
      return Promise.resolve(false);
    }
    inflight = true;
    state.lastCheck = now;
    save();
    return nativeFetch.call(window, LATEST_RELEASE_API, {
      credentials: 'omit',
      cache: 'no-store',
      headers: {'Accept': 'application/vnd.github+json'}
    }).then(function(response) {
      if (!response.ok) throw new Error('HTTP ' + response.status);
      return response.json();
    }).then(function(release) {
      var tag = release && release.tag_name;
      var assets = release && Array.isArray(release.assets) ? release.assets : [];
      var hasApp = assets.some(function(asset) {
        return asset && asset.name === IPA_NAME;
      });
      state.latest = parseVersion(tag) && hasApp ?
          {version: String(tag).replace(/^v/, ''), at: Date.now()} : null;
      save();
      console.info(LOG, 'installed', installedVersion(), 'latest',
          tag || '?', hasApp ? '' : '(no Apple TV app yet)');
      consider();
      return true;
    }).catch(function(e) {
      console.warn(LOG, 'check failed:', e && e.message ? e.message : e);
      return false;
    }).then(function(result) {
      inflight = false;
      return result;
    });
  }

  // Shows the banner if the latest release is newer than this app and the
  // user has not seen it today.
  function consider() {
    var latest = state.latest;
    var current = installedVersion();
    if (!latest || !isNewer(latest.version, current)) return;
    var shown = state.shown;
    var since = Date.now() - (shown ? +shown.at || 0 : 0);
    if (shown && shown.version === latest.version && since >= 0 &&
        since < REMIND_AFTER_MS) {
      return;
    }
    pending = {version: latest.version, installed: current};
    showWhenIdle();
  }

  // ---------------------------------------------------------------------
  // Banner.
  function videoPlaying() {
    var videos = document.querySelectorAll('video');
    for (var i = 0; i < videos.length; i++) {
      var v = videos[i];
      if (!v.paused && !v.ended && v.readyState > 2) return true;
    }
    return false;
  }

  function showWhenIdle() {
    clearTimeout(retryTimer);
    if (!pending) return;
    if (document.hidden || !document.body || videoPlaying()) {
      // Never cover a video: try again later.
      retryTimer = setTimeout(showWhenIdle, BUSY_RETRY_MS);
      return;
    }
    var notice = pending;
    pending = null;
    state.shown = {version: notice.version, at: Date.now()};
    save();
    show(notice);
  }

  function texts(notice) {
    var lang = String(document.documentElement.lang || navigator.language || '');
    if (/^fr/i.test(lang)) {
      return {
        title: 'Mise à jour disponible : TizenTube Cobalt ' + notice.version,
        body: 'Version installée : ' + (notice.installed || '?') +
            '. Installez la nouvelle version depuis votre Mac ' +
            '(installer-apple-tv.sh) ou avec ATVLoadly.'
      };
    }
    return {
      title: 'Update available: TizenTube Cobalt ' + notice.version,
      body: 'Installed version: ' + (notice.installed || '?') +
          '. Install the new version from your Mac (installer-apple-tv.sh) ' +
          'or with ATVLoadly.'
    };
  }

  function hide() {
    clearTimeout(hideTimer);
    var old = document.getElementById(BANNER_ID);
    if (old && old.parentNode) old.parentNode.removeChild(old);
  }

  function show(notice) {
    hide();
    var t = texts(notice);
    var box = document.createElement('div');
    box.id = BANNER_ID;
    box.setAttribute('role', 'status');
    box.style.cssText = [
      'position:fixed', 'top:3.5vh', 'right:2.5vw', 'z-index:2147483647',
      'max-width:40vw', 'padding:1.8vh 1.5vw', 'box-sizing:border-box',
      'background:rgba(18,18,18,0.94)', 'color:#fff',
      'border-left:0.35vw solid #ff4e45', 'border-radius:0.5vw',
      'box-shadow:0 0.6vh 2.4vh rgba(0,0,0,0.5)',
      'font-family:"YouTube Noto",Roboto,Arial,sans-serif',
      'pointer-events:none'
    ].join(';');
    var title = document.createElement('div');
    title.textContent = t.title;
    title.style.cssText = 'font-size:2.8vh;font-weight:500;margin-bottom:0.9vh';
    var body = document.createElement('div');
    body.textContent = t.body;
    body.style.cssText = 'font-size:2.3vh;line-height:1.35;color:#ddd';
    box.appendChild(title);
    box.appendChild(body);
    document.body.appendChild(box);
    hideTimer = setTimeout(hide, SHOW_MS);
    console.info(LOG, t.title);
  }

  // ---------------------------------------------------------------------
  // Schedule: never during startup.
  function scheduledCheck() {
    check(false);
    setTimeout(scheduledCheck, PERIODIC_CHECK_MS);
  }
  setTimeout(scheduledCheck, FIRST_CHECK_MS);

  window.__ttcUpdateNotice = {
    // Called by the updater glue when the userscript checks for updates.
    check: function() {
      var wait = Math.max(0, FIRST_CHECK_MS - (Date.now() - startedAt));
      if (wait > 0) return;  // The first scheduled check is close.
      check(false);
    },
    checkNow: function() {
      return check(true);
    },
    preview: function() {
      show({version: (state.latest && state.latest.version) || '9.9.9',
            installed: installedVersion()});
    },
    state: function() {
      return nativeParse(nativeStringify({
        installed: installedVersion(),
        saved: state,
        pending: pending,
        inflight: inflight
      }));
    },
    _isNewer: isNewer
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_UPDATE_NOTICE_SCRIPT_H_
