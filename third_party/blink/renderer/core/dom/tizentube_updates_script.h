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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_UPDATES_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_UPDATES_SCRIPT_H_

namespace blink {

// Updates: the "Updates" menu, the choice of update channel, and the notice
// of a new version on Apple TV.
//
// Channels (setting ttcUpdateChannel in the userscript's configuration):
//  - "stable" (default): the latest GitHub release that is not a pre-release;
//  - "beta": the highest version, pre-releases included. Betas are tagged
//    vX.Y.Z-beta.N and come before the stable vX.Y.Z, which beta users get
//    too.
//
// The menu opens from the settings page (tizentube_audio_settings_script.h
// adds the entry). The channel is also added to the TizenTube userscript's own
// "Updater" menu, and its "Check for updates" runs the check of this script,
// which always asks GitHub and says what it found.
//
// Android TV: TizenTubeUpdater.java downloads and installs updates by itself.
// This script tells it the channel, and drives it with the
// "tizentube-updater:" commands of h5vcc.tizentube.InstallAppFromURL().
//
// Apple TV: the app cannot install updates, they are sideloaded (ATVLoadly, or
// install-apple-tv.sh on a Mac). A banner shows for 15 seconds in the top
// right corner when a newer version has the Apple TV app
// (TizenTube-Cobalt-tvOS.ipa, which the CI adds some time after the Android
// APK). It waits while a video plays, and shows at most once a day per
// version.
//
// The check runs a minute after startup, then every 6 hours, at most once
// every 30 minutes unless the user asks.
//
// From the remote inspector: window.__ttcUpdates.state() shows what it knows,
// window.__ttcUpdates.checkNow() checks at once and
// window.__ttcUpdates.preview() shows the banner.
//
// Runs in the main world, before the userscript, and only builds DOM nodes (no
// innerHTML), so neither YouTube's CSP nor its Trusted Types policy is an
// issue; api.github.com is allowed in content_security_policy.cc.
inline constexpr char kTizenTubeUpdatesScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcUpdates) return;

  // Keep in sync with RELEASE_REPO in TizenTubeUpdater.java.
  var RELEASE_REPO = 'DominoLeChat/TizenTubeCobalt';
  // The repository whose releases the userscript asks for.
  var UPSTREAM_REPO = 'reisxd/TizenTubeCobalt';
  var API = 'https://api.github.com/repos/';
  var RELEASES_API = API + RELEASE_REPO + '/releases';
  var IPA_NAME = 'TizenTube-Cobalt-tvOS.ipa';
  var CONFIG_KEY = 'ytaf-configuration';
  var CHANNEL_KEY = 'ttcUpdateChannel';
  var STATE_KEY = 'tizentube.updates';
  var MENU_ID = 'ttc-updates';
  var ACTION = 'TTC_UPDATES';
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
  var state = load();
  var inflight = null;
  var pending = null;
  var retryTimer = 0;
  var hideTimer = 0;

  // ---------------------------------------------------------------------
  // The app.
  function native(command) {
    try {
      return window.h5vcc.tizentube.InstallAppFromURL(command) === true;
    } catch (e) {
      return false;
    }
  }
  // False on Apple TV.
  var canInstall = native('tizentube-updater:supported');

  function installedVersion() {
    try {
      return String(window.h5vcc.tizentube.GetVersion() || '');
    } catch (e) {
      return '';
    }
  }

  // Labels in English, or in French when YouTube's interface is in French
  // (same rule as tizentube_audio_settings_script.h).
  function isFrench() {
    var lang = '';
    try {
      lang = window.yt && window.yt.config_ && window.yt.config_.HL;
      if (!lang) {
        var m = /(?:^|;\s*)PREF=[^;]*\bhl=([A-Za-z_-]+)/.exec(
            document.cookie || '');
        lang = m ? m[1] :
            document.documentElement.lang || navigator.language;
      }
    } catch (e) {}
    return /^fr\b/i.test(String(lang || ''));
  }
  function L(en, fr) { return isFrench() ? fr : en; }

  // ---------------------------------------------------------------------
  // Versions.
  // X.Y.Z, or X.Y.Z-beta.N (N from 1 to 98), which comes before X.Y.Z.
  function parseVersion(v) {
    var m = /^v?(\d{1,4})\.(\d{1,4})\.(\d{1,4})(?:-beta\.([1-9]\d?))?$/.exec(
        String(v || '').trim());
    if (!m || m[4] === '99') return null;
    return [+m[1], +m[2], +m[3], m[4] ? +m[4] : 99];
  }

  // True when `candidate` is strictly newer than `current`; anything else
  // than these versions is never newer (same rule as ReleaseVersions.java).
  function isNewer(candidate, current) {
    var a = parseVersion(candidate), b = parseVersion(current);
    if (!a || !b) return false;
    for (var i = 0; i < a.length; i++) {
      if (a[i] !== b[i]) return a[i] > b[i];
    }
    return false;
  }

  // ---------------------------------------------------------------------
  // Channel.
  function channel() {
    try {
      var config = nativeParse(localStorage.getItem(CONFIG_KEY) || '{}');
      return config && config[CHANNEL_KEY] === 'beta' ? 'beta' : 'stable';
    } catch (e) {
      return 'stable';
    }
  }
  function channelName() {
    return channel() === 'beta' ? L('Beta', 'Bêta') : 'Stable';
  }

  // ---------------------------------------------------------------------
  // Saved state: last successful check and its channel, latest release seen,
  // last banner shown.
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

  // The latest version of the current channel if it is newer than this app.
  function available() {
    var latest = state.channel === channel() ? state.latest : null;
    return latest && isNewer(latest.version, installedVersion()) ? latest :
                                                                   null;
  }

  // ---------------------------------------------------------------------
  // GitHub.
  function hasApp(release) {
    var assets = Array.isArray(release.assets) ? release.assets : [];
    return assets.some(function(asset) {
      var name = String(asset && asset.name || '');
      return canInstall ? /\.apk$/i.test(name) : name === IPA_NAME;
    });
  }

  // The highest version of `releases` that this device can install, or null.
  // Test builds (other tags) and drafts are left out.
  function pickRelease(releases) {
    var best = null;
    releases.forEach(function(release) {
      if (!release || release.draft || !parseVersion(release.tag_name) ||
          !hasApp(release)) {
        return;
      }
      if (!best || isNewer(release.tag_name, best.tag_name)) best = release;
    });
    return best;
  }

  function fetchRelease(forChannel) {
    var url = RELEASES_API +
        (forChannel === 'beta' ? '?per_page=30' : '/latest');
    return nativeFetch.call(window, url, {
      credentials: 'omit',
      cache: 'no-store',
      headers: {'Accept': 'application/vnd.github+json'}
    }).then(function(response) {
      if (!response.ok) throw new Error('HTTP ' + response.status);
      return response.json();
    }).then(function(answer) {
      return pickRelease(Array.isArray(answer) ? answer : [answer]);
    });
  }

  function apkUrl(release) {
    var url = '';
    release.assets.forEach(function(asset) {
      var name = String(asset && asset.name || '');
      if (!/\.apk$/i.test(name)) return;
      if (!url || !/-(arm|arm64|x86|x86_64)\.apk$/i.test(name)) {
        url = asset.browser_download_url;
      }
    });
    return url;
  }

  // Asks GitHub and updates the state. Resolves to true if it got an answer.
  // A check already running is shared.
  function check(force) {
    if (inflight) return inflight;
    var now = Date.now();
    var last = +state.lastCheck || 0;
    if (!force && state.channel === channel() && now - last >= 0 &&
        now - last < MIN_CHECK_INTERVAL_MS) {
      consider();
      return Promise.resolve(false);
    }
    function run() {
      var wanted = channel();
      return fetchRelease(wanted).then(function(release) {
        // The channel changed meanwhile: this answer is for the other one.
        if (channel() !== wanted) return run();
        state.channel = wanted;
        state.lastCheck = Date.now();
        state.latest = release ? {
          version: String(release.tag_name).replace(/^v/, ''),
          url: canInstall ? apkUrl(release) : ''
        } : null;
        save();
        console.info(LOG, 'installed', installedVersion(), wanted, 'channel:',
            state.latest ? state.latest.version : 'nothing to install');
        consider();
        return true;
      });
    }
    inflight = run().catch(function(e) {
      console.warn(LOG, 'check failed:', e && e.message ? e.message : e);
      return false;
    }).then(function(result) {
      inflight = null;
      return result;
    });
    return inflight;
  }

  // Apple TV: shows the banner if there is a newer version and the user has
  // not seen it today.
  function consider() {
    if (canInstall) return;
    var latest = available();
    if (!latest) return;
    var shown = state.shown;
    var since = Date.now() - (shown ? +shown.at || 0 : 0);
    if (shown && shown.version === latest.version && since >= 0 &&
        since < REMIND_AFTER_MS) {
      return;
    }
    pending = {version: latest.version, installed: installedVersion()};
    showWhenIdle();
  }

  // ---------------------------------------------------------------------
  // Banner (Apple TV).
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

  // "2.6.7-beta.2" as "2.6.7 beta 2".
  function versionLabel(version) {
    return String(version || '?').replace('-beta.', L(' beta ', ' bêta '));
  }

  function hide() {
    clearTimeout(hideTimer);
    var old = document.getElementById(BANNER_ID);
    if (old && old.parentNode) old.parentNode.removeChild(old);
  }

  function show(notice) {
    hide();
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
    title.textContent = L('Update available: TizenTube Cobalt ',
                          'Mise à jour disponible : TizenTube Cobalt ') +
        versionLabel(notice.version);
    title.style.cssText = 'font-size:2.8vh;font-weight:500;margin-bottom:0.9vh';
    var body = document.createElement('div');
    body.textContent = L('Installed version: ', 'Version installée : ') +
        versionLabel(notice.installed) +
        L('. Install the new version with ATVLoadly or from your Mac ' +
              '(install-apple-tv.sh).',
          '. Installez la nouvelle version avec ATVLoadly ou depuis votre ' +
              'Mac (install-apple-tv.sh).');
    body.style.cssText = 'font-size:2.3vh;line-height:1.35;color:#ddd';
    box.appendChild(title);
    box.appendChild(body);
    document.body.appendChild(box);
    hideTimer = setTimeout(hide, SHOW_MS);
    console.info(LOG, title.textContent);
  }

  // ---------------------------------------------------------------------
  // "Updates" menu, drawn by the userscript (OPTIONS_SHOW).
  function resolveCommand(command) {
    var apps = window._yttv;
    for (var name in apps) {
      var instance = apps[name] && apps[name].instance;
      if (instance && typeof instance.resolveCommand === 'function') {
        return instance.resolveCommand(command);
      }
    }
  }

  function toast(title, subtitle) {
    resolveCommand({openPopupAction: {popupType: 'TOAST', popup: {
      overlayToastRenderer: {title: {simpleText: title},
                             subtitle: {simpleText: subtitle}}}}});
  }

  function availableTitle(latest) {
    return L('Update available: ', 'Mise à jour disponible : ') +
        versionLabel(latest.version);
  }

  function upToDateText() {
    var latest = state.latest;
    if (latest && isNewer(installedVersion(), latest.version)) {
      return L('Installed version newer than the channel\'s latest (' +
                   versionLabel(latest.version) + '): the next one will be offered',
               'Version installée plus récente que la dernière du canal (' +
                   versionLabel(latest.version) + ') : la prochaine sera proposée');
    }
    return L('No update available', 'Aucune mise à jour disponible');
  }

  function statusText() {
    var latest = available();
    if (!latest) {
      return state.channel === channel() && state.lastCheck ? upToDateText() :
          L('Not checked yet', 'Pas encore vérifié');
    }
    if (!canInstall) {
      return L('To install with ATVLoadly or from a Mac',
               'À installer avec ATVLoadly ou depuis un Mac');
    }
    if (native('tizentube-updater:has:' + latest.version)) {
      return L('Downloaded, ready to install', 'Téléchargée, prête à installer');
    }
    return native('tizentube-updater:downloading') ?
        L('Downloading in the background', 'Téléchargement en arrière-plan') :
        L('Select to download and install',
          'Sélectionnez pour télécharger et installer');
  }

  function item(title, subtitle, op) {
    return {
      compactLinkRenderer: {
        title: {simpleText: title},
        subtitle: {simpleText: subtitle},
        icon: {iconType: 'SYSTEM_UPDATE'},
        serviceEndpoint: {commandExecutorCommand: {commands: [
          {customAction: {action: ACTION, parameters: {op: op}}}]}}
      }
    };
  }

  function channelOptions() {
    return [
      {
        name: L('Stable channel', 'Canal stable'),
        subtitle: L('Recommended: tested versions only',
                    'Recommandé : uniquement les versions testées'),
        icon: 'SYSTEM_UPDATE', key: CHANNEL_KEY, value: 'stable'
      },
      {
        name: L('Beta channel', 'Canal bêta'),
        subtitle: L('Early versions, may have bugs',
                    'Versions en avance, avec des bugs possibles'),
        icon: 'SYSTEM_UPDATE', key: CHANNEL_KEY, value: 'beta'
      }
    ];
  }

  function menuOptions() {
    var latest = available();
    var options = [];
    if (latest && canInstall) {
      options.push(item(L('Install version ', 'Installer la version ') +
                            versionLabel(latest.version),
                        statusText(), 'install'));
    } else if (latest) {
      options.push(item(availableTitle(latest), statusText(), 'check'));
    }
    options.push(item(L('Check for updates', 'Rechercher des mises à jour'),
                      latest ? L('Ask GitHub again', 'Interroger à nouveau GitHub') :
                               statusText(), 'check'));
    return options.concat(channelOptions());
  }

  function menuCommand(update) {
    return {customAction: {action: 'OPTIONS_SHOW', parameters: {
      options: menuOptions(),
      selectedIndex: 0,
      update: update,
      menuId: MENU_ID,
      menuHeader: {
        title: L('Updates', 'Mises à jour'),
        subtitle: L('Installed version: ', 'Version installée : ') +
            versionLabel(installedVersion())
      }
    }}};
  }

  // Entry of the settings page.
  function settingItem() {
    var title = L('Updates', 'Mises à jour');
    var latest = available();
    return {
      settingActionRenderer: {
        title: {runs: [{text: title}]},
        summary: {runs: [{text: 'Version ' + versionLabel(installedVersion()) +
            L(' · Channel: ', ' · Canal : ') + channelName() +
            (latest ? ' · ' + availableTitle(latest) : '')}]},
        actionLabel: {runs: [{text: title}]},
        serviceEndpoint: menuCommand(false),
        itemId: 'tizentube_updates_open_action',
        trackingParams: 'null',
        thumbnail: {thumbnails: [
          {url: 'https://www.gstatic.com/ytlr/img/parent_code.png'}]}
      }
    };
  }

  // A check the user asked for: always asks GitHub, always answers.
  function userCheck(fromOwnMenu) {
    return check(true).then(function(ok) {
      if (!ok) {
        toast(L('Update check failed', 'Échec de la vérification'),
              L('GitHub could not be reached, try again later',
                'GitHub est injoignable, réessayez plus tard'));
        return;
      }
      var latest = available();
      // Android TV: download it now, it is offered as soon as it is ready.
      if (latest && canInstall) native('tizentube-updater:check-now');
      if (latest || fromOwnMenu) resolveCommand(menuCommand(fromOwnMenu));
      if (!latest) {
        toast(upToDateText(), L('Installed version: ', 'Version installée : ') +
            versionLabel(installedVersion()) + L(' · Channel: ', ' · Canal : ') +
            channelName());
      }
    });
  }

  function install() {
    var latest = available();
    if (!latest || !canInstall) return;
    var ready = native('tizentube-updater:has:' + latest.version);
    native(latest.url);
    if (!ready) {
      toast(L('Downloading version ', 'Téléchargement de la version ') +
                versionLabel(latest.version),
            L('The installation starts when it is done',
              'L\'installation démarre dès qu\'il est terminé'));
    }
  }

  function findAction(command) {
    if (!command) return null;
    var action = command.customAction;
    if (action && (action.action === ACTION ||
                   action.action === 'CHECK_FOR_UPDATES')) {
      return action;
    }
    var executor = command.commandExecutorCommand;
    var commands = executor && Array.isArray(executor.commands) ?
        executor.commands : [];
    for (var i = 0; i < commands.length; i++) {
      var found = findAction(commands[i]);
      if (found) return found;
    }
    return null;
  }

  // Called by the resolveCommand() hook of tizentube_audio_settings_script.h
  // for every command. Returns true if the command is handled here.
  function handleCommand(command) {
    var action = findAction(command);
    if (!action) return false;
    if (action.action === 'CHECK_FOR_UPDATES') {
      userCheck(false);
    } else if (action.parameters && action.parameters.op === 'install') {
      install();
    } else {
      userCheck(true);
    }
    return true;
  }

  // Called by the same hook with the parameters of every OPTIONS_SHOW: fresh
  // labels for this menu, and the channel in the userscript's updater menu.
  function refreshMenu(parameters) {
    if (parameters.menuId === MENU_ID) {
      parameters.options = menuOptions();
      return;
    }
    var options = parameters.options;
    if (!Array.isArray(options)) return;
    var isUpdater = options.some(function(option) {
      var link = option && option.compactLinkRenderer;
      return !!link && !!findAction(link.serviceEndpoint);
    });
    var hasChannel = options.some(function(option) {
      return !!option && option.key === CHANNEL_KEY;
    });
    if (isUpdater && !hasChannel) {
      parameters.options = options.concat(channelOptions());
    }
  }

  // The userscript stores the choice in its configuration: pick it up there.
  var lastConfig = null;
  var lastChannel = channel();
  native('tizentube-updater:channel:' + lastChannel);
  setInterval(function() {
    var raw = null;
    try {
      raw = localStorage.getItem(CONFIG_KEY);
    } catch (e) {}
    if (raw === lastConfig) return;
    lastConfig = raw;
    var current = channel();
    if (current === lastChannel) return;
    lastChannel = current;
    pending = null;
    native('tizentube-updater:channel:' + current);
    userChannelCheck();
  }, 1000);

  function userChannelCheck() {
    check(true).then(function(ok) {
      var latest = available();
      toast(L('Update channel: ', 'Canal de mise à jour : ') + channelName(),
            !ok ? L('GitHub could not be reached, the check will run later',
                    'GitHub est injoignable, la vérification se fera plus tard') :
            latest ? availableTitle(latest) : upToDateText());
    });
  }

  // ---------------------------------------------------------------------
  // The userscript's own check, which asks for the latest release of the
  // upstream repository a few seconds after startup, and shows its "update
  // available" menu when the version differs from the installed one.
  // Android TV: it hears about an update only once the APK is on the device,
  // so that its "Update now" button installs it at once; until then the app
  // downloads in the background. Apple TV: always up to date, the banner
  // above tells the user instead.
  function jsonResponse(body) {
    return new Response(nativeStringify(body),
        {status: 200, headers: {'Content-Type': 'application/json'}});
  }

  // The userscript looks for an asset named "...arm64.apk" or "...arm.apk"
  // before it compares versions.
  function archAssets(name, url) {
    return ['arm64.apk', 'arm.apk'].map(function(suffix) {
      return {name: name + '-' + suffix, browser_download_url: url};
    });
  }

  function upToDateRelease() {
    var version = installedVersion();
    return {
      tag_name: 'v' + version,
      published_at: new Date().toISOString(),
      body: '',
      assets: archAssets('TizenTubeCobalt-v' + version,
                         'https://github.com/' + RELEASE_REPO + '/releases')
    };
  }

  function answerUserscript() {
    if (!canInstall || !native('tizentube-updater:ready')) {
      native('tizentube-updater:check');
      return Promise.resolve(jsonResponse(upToDateRelease()));
    }
    return fetchRelease(channel()).then(function(release) {
      if (!release || !isNewer(release.tag_name, installedVersion())) {
        return upToDateRelease();
      }
      release.assets = archAssets('TizenTubeCobalt-' + release.tag_name,
                                  apkUrl(release));
      return release;
    }).catch(upToDateRelease).then(jsonResponse);
  }

  window.fetch = function(input, init) {
    var from = API + UPSTREAM_REPO + '/';
    if (typeof input !== 'string' || input.indexOf(from) !== 0) {
      return nativeFetch.apply(this, arguments);
    }
    if (input.indexOf('/releases/latest') !== -1) return answerUserscript();
    return nativeFetch.call(this,
        input.replace(from, API + RELEASE_REPO + '/'), init);
  };

  // ---------------------------------------------------------------------
  // Schedule: never during startup.
  function scheduledCheck() {
    check(false);
    setTimeout(scheduledCheck, PERIODIC_CHECK_MS);
  }
  setTimeout(scheduledCheck, FIRST_CHECK_MS);

  window.__ttcUpdates = {
    settingItem: settingItem,
    handleCommand: handleCommand,
    refreshMenu: refreshMenu,
    checkNow: function() { return check(true); },
    preview: function() {
      show({version: (state.latest && state.latest.version) || '9.9.9',
            installed: installedVersion()});
    },
    state: function() {
      return nativeParse(nativeStringify({
        installed: installedVersion(),
        channel: channel(),
        canInstall: canInstall,
        saved: state,
        pending: pending,
        inflight: !!inflight
      }));
    },
    _isNewer: isNewer
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_UPDATES_SCRIPT_H_
