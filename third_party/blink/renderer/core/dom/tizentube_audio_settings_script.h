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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_AUDIO_SETTINGS_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_AUDIO_SETTINGS_SCRIPT_H_

namespace blink {

// Adds an "Amélioration du son" entry to the YouTube settings page, right
// below the "TizenTube Settings" entry, and forwards the chosen values to
// h5vcc.tizentube.SetAudioEnhancement() (see
// starboard/shared/starboard/player/filter/audio_enhancer.h).
//
// It reuses the TizenTube userscript's own menus: the entry opens an
// OPTIONS_SHOW custom action, which the userscript renders as a popup and
// whose choices it stores in its configuration (localStorage
// "ytaf-configuration"). The values are read back from there, so they persist
// across launches.
//
// Must run before the userscript: the JSON.parse() wrapper installed here then
// runs first, so the userscript's own entry, which it unshift()s into the
// settings page, ends up just above this one.
inline constexpr char kTizenTubeAudioSettingsScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcAudioSettings) return;
  window.__ttcAudioSettings = true;

  // Captured before anything wraps it, so that reading the configuration
  // doesn't go through the userscript's JSON.parse() hooks.
  var nativeParse = JSON.parse;
  var CONFIG_KEY = 'ytaf-configuration';
  var KEYS = {
    enabled: 'ttcAudioEnabled',
    bass: 'ttcAudioBass',
    clarity: 'ttcAudioClarity',
    treble: 'ttcAudioTreble',
    width: 'ttcAudioWidth',
    bestStream: 'ttcBestAudioStream'
  };
  var DEFAULTS = {
    ttcAudioEnabled: false,
    ttcAudioBass: 50,
    ttcAudioClarity: 50,
    ttcAudioTreble: 50,
    ttcAudioWidth: 0,
    ttcBestAudioStream: true
  };

  function readConfig() {
    try {
      var config = nativeParse(window.localStorage[CONFIG_KEY]);
      return config && typeof config === 'object' ? config : null;
    } catch (e) {
      return null;
    }
  }

  // Give the levels a default, so that the menus show a selected value and
  // switching the enhancement on does something right away.
  (function seedDefaults() {
    var config = readConfig() || {};
    var changed = false;
    for (var key in DEFAULTS) {
      if (config[key] === undefined) {
        config[key] = DEFAULTS[key];
        changed = true;
      }
    }
    if (changed) {
      try {
        window.localStorage[CONFIG_KEY] = JSON.stringify(config);
      } catch (e) {}
    }
  })();

  function level(config, key) {
    var value = Number(config[key]);
    if (!isFinite(value)) value = DEFAULTS[key];
    return Math.max(0, Math.min(100, Math.round(value)));
  }

  var lastRaw = null;
  var lastApplied = null;
  function applySettings() {
    var raw = window.localStorage[CONFIG_KEY];
    if (raw === lastRaw && lastApplied !== null) return;
    lastRaw = raw;
    var config = readConfig() || DEFAULTS;
    var settings = [
      config[KEYS.enabled] === true,
      level(config, KEYS.bass),
      level(config, KEYS.clarity),
      level(config, KEYS.treble),
      level(config, KEYS.width)
    ];
    var signature = settings.join(',');
    if (signature === lastApplied) return;
    var bridge = window.h5vcc && window.h5vcc.tizentube;
    if (!bridge || typeof bridge.SetAudioEnhancement !== 'function') return;
    try {
      bridge.SetAudioEnhancement(settings[0], settings[1], settings[2],
                                 settings[3], settings[4]);
      lastApplied = signature;
    } catch (e) {
      console.warn('TizenTube audio enhancement:', e);
    }
  }
  applySettings();
  // The userscript writes its configuration to localStorage when a choice is
  // made in its menus; pick changes up from there.
  setInterval(applySettings, 1000);

  function levelMenu(header, key, subtitle) {
    var options = [];
    var steps = [0, 25, 50, 75, 100];
    for (var i = 0; i < steps.length; i++) {
      options.push({
        name: steps[i] === 0 ? 'Désactivé' : steps[i] + ' %',
        key: key,
        value: steps[i]
      });
    }
    return {
      name: header,
      subtitle: subtitle,
      value: null,
      menuId: 'ttc-audio-' + key,
      menuHeader: header,
      options: options
    };
  }

  function audioMenu() {
    return {
      customAction: {
        action: 'OPTIONS_SHOW',
        parameters: {
          options: [
            {
              name: 'Toujours le meilleur flux audio',
              subtitle: 'Écarte les flux audio de plus faible débit',
              value: KEYS.bestStream
            },
            {
              name: 'Activer l\'amélioration du son',
              subtitle: 'Sans effet en passthrough Dolby (AC-3/E-AC-3)',
              value: KEYS.enabled
            },
            levelMenu('Basses', KEYS.bass, 'Renforce le grave, jusqu\'à +9 dB'),
            levelMenu('Clarté', KEYS.clarity,
                      'Fait ressortir voix et instruments, jusqu\'à +5 dB'),
            levelMenu('Restauration des aigus', KEYS.treble,
                      'Recrée les aigus coupés par la compression'),
            levelMenu('Largeur stéréo', KEYS.width,
                      'Élargit la scène sonore (stéréo uniquement)')
          ],
          selectedIndex: 0,
          update: false,
          menuId: 'ttc-audio-settings',
          menuHeader: 'Amélioration du son'
        }
      }
    };
  }

  function audioCategory() {
    var title = 'Amélioration du son';
    return {
      settingCategoryCollectionRenderer: {
        categoryId: 'tizentube_audio_category',
        focused: false,
        trackingParams: 'null',
        items: [{
          settingActionRenderer: {
            title: {runs: [{text: title}]},
            summary: {runs: [{text: 'Basses, clarté, aigus et largeur stéréo'}]},
            actionLabel: {runs: [{text: title}]},
            serviceEndpoint: audioMenu(),
            itemId: 'tizentube_audio_open_action',
            trackingParams: 'null',
            thumbnail: {thumbnails: [
              {url: 'https://www.gstatic.com/ytlr/img/parent_code.png'}]}
          }
        }]
      }
    };
  }

  function isSettingsPage(response) {
    if (!response || typeof response !== 'object' ||
        !Array.isArray(response.items) || !response.title ||
        !response.title.runs) {
      return false;
    }
    var hasCategory = false;
    for (var i = 0; i < response.items.length; i++) {
      var category = response.items[i] &&
                     response.items[i].settingCategoryCollectionRenderer;
      if (!category) continue;
      if (category.categoryId === 'tizentube_audio_category') return false;
      hasCategory = true;
    }
    return hasCategory;
  }

  // Player shortcut: an "Amélioration du son" item in the player's settings
  // panel (the popup with quality and speed), to adjust while watching. The
  // userscript adds its own items to that popup the same way, in its
  // resolveCommand() hook; whichever hook runs first, both see the popup.
  var PLAYER_ITEM_ID = 'ttc-audio-player-item';
  function addPlayerShortcut(command) {
    var popup = command && command.openPopupAction;
    if (!popup || popup.uniqueId !== 'playback-settings') return;
    var list;
    try {
      list = popup.popup.overlaySectionRenderer.overlay.overlayTwoPanelRenderer
                 .actionPanel.overlayPanelRenderer.content
                 .overlayPanelItemListRenderer;
    } catch (e) {
      return;
    }
    if (!list || !Array.isArray(list.items)) return;
    var config = readConfig() || DEFAULTS;
    var subtitle = config[KEYS.enabled] === true ? 'Activée' : 'Désactivée';
    for (var i = 0; i < list.items.length; i++) {
      // The app may reuse the same popup command: refresh, don't duplicate.
      if (list.items[i] && list.items[i].ttcAudioItem === PLAYER_ITEM_ID) {
        list.items[i].compactLinkRenderer.subtitle = {simpleText: subtitle};
        return;
      }
    }
    var item = {
      ttcAudioItem: PLAYER_ITEM_ID,
      compactLinkRenderer: {
        title: {simpleText: 'Amélioration du son'},
        subtitle: {simpleText: subtitle},
        icon: {iconType: 'VOLUME_UP'},
        secondaryIcon: {iconType: 'CHEVRON_RIGHT'},
        serviceEndpoint: {commandExecutorCommand: {commands: [audioMenu()]}}
      }
    };
    list.items.splice(Math.min(2, list.items.length), 0, item);
  }

  function hookResolveCommand() {
    var apps = window._yttv;
    if (!apps) return false;
    for (var name in apps) {
      var app = apps[name];
      var instance = app && app.instance;
      if (!instance || typeof instance.resolveCommand !== 'function') continue;
      if (instance.resolveCommand.ttcAudioHooked) return true;
      var original = instance.resolveCommand;
      var hooked = function(command, options) {
        try {
          addPlayerShortcut(command);
        } catch (e) {}
        return original.apply(this, arguments);
      };
      hooked.ttcAudioHooked = true;
      instance.resolveCommand = hooked;
      return true;
    }
    return false;
  }
  (function waitForApp() {
    var attempts = 0;
    var timer = setInterval(function() {
      // Keep the hook in place if the app or the userscript replaces
      // resolveCommand(); a hook already in the chain is detected above only
      // when it is the outermost one, so re-check for a while.
      hookResolveCommand();
      if (++attempts >= 120) clearInterval(timer);
    }, 500);
  })();

  // Best audio stream: in a player response, keep only the highest-bitrate
  // AAC/Opus stream of each audio track, so the player can't settle for a
  // lower one (e.g. Opus 251 when a 256 kb/s Premium stream, itag 141 or 774,
  // is offered). Non-DRC ("stable volume" off) streams are preferred. Other
  // codecs (AC-3/E-AC-3 surround) and video streams are left alone.
  function isAudio(format) {
    return format && typeof format.mimeType === 'string' &&
           format.mimeType.indexOf('audio/') === 0;
  }
  function describe(format) {
    return format.itag + ' ' + format.mimeType.replace(/^audio\//, '')
               .replace(/; codecs="(.*)"/, ' $1') + ' ' +
           Math.round((format.averageBitrate || format.bitrate || 0) / 1000) +
           'k' + (format.isDrc ? ' drc' : '') +
           (format.audioTrack ? ' [' + format.audioTrack.id + ']' : '');
  }
  function isSupported(format) {
    try {
      return !window.MediaSource || !MediaSource.isTypeSupported ||
             MediaSource.isTypeSupported(format.mimeType);
    } catch (e) {
      return true;
    }
  }
  function keepBestAudio(streamingData) {
    var config = readConfig() || DEFAULTS;
    if (config[KEYS.bestStream] === false) return;
    var formats = streamingData.adaptiveFormats;
    var groups = {};
    var audio = [];
    for (var i = 0; i < formats.length; i++) {
      var format = formats[i];
      if (!isAudio(format)) continue;
      audio.push(format);
      if (!/opus|mp4a/.test(format.mimeType) || !isSupported(format)) continue;
      var track = (format.audioTrack && format.audioTrack.id) || '';
      (groups[track] = groups[track] || []).push(format);
    }
    if (audio.length === 0) return;
    var removed = [];
    for (var track in groups) {
      var group = groups[track];
      var pool = group.filter(function(f) { return !f.isDrc; });
      if (pool.length === 0) pool = group;
      var best = pool[0];
      for (var j = 1; j < pool.length; j++) {
        var rate = pool[j].averageBitrate || pool[j].bitrate || 0;
        if (rate > (best.averageBitrate || best.bitrate || 0)) best = pool[j];
      }
      for (var k = 0; k < group.length; k++) {
        if (group[k] !== best) removed.push(group[k]);
      }
    }
    console.info('[TizenTube audio] streams offered: ' +
                 audio.map(describe).join(', '));
    if (removed.length === 0) return;
    streamingData.adaptiveFormats = formats.filter(function(f) {
      return removed.indexOf(f) === -1;
    });
    console.info('[TizenTube audio] kept: ' +
                 streamingData.adaptiveFormats.filter(isAudio).map(describe)
                     .join(', '));
  }

  JSON.parse = function() {
    var result = nativeParse.apply(this, arguments);
    try {
      if (isSettingsPage(result)) result.items.unshift(audioCategory());
      if (result && result.streamingData &&
          Array.isArray(result.streamingData.adaptiveFormats)) {
        keepBestAudio(result.streamingData);
      }
    } catch (e) {}
    return result;
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_AUDIO_SETTINGS_SCRIPT_H_
