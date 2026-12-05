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
    preampDb: 'ttcAudioPreampDb',
    bassDb: 'ttcAudioBassDb',
    bassHz: 'ttcAudioBassHz',
    clarityDb: 'ttcAudioClarityDb',
    clarityHz: 'ttcAudioClarityHz',
    trebleLevel: 'ttcAudioTrebleLevel',
    widthDb: 'ttcAudioWidthDb',
    bestStream: 'ttcBestAudioStream'
  };
  var TREBLE_OFF = -60;
  // Treble restoration, DSEE style: a single level from 0 (off) to +6, each
  // step 3 dB more regenerated treble above a fixed 10 kHz.
  var TREBLE_LEVEL_DB = [TREBLE_OFF, -24, -21, -18, -15, -12, -9];
  var TREBLE_HZ = 10000;
  // Neutral defaults that suit any device: every boost at 0 dB, only a light
  // treble restoration. Everything else is left to the user.
  var DEFAULTS_VERSION = 2;
  var DEFAULTS = {
    ttcAudioEnabled: true,
    ttcAudioPreampDb: 0,
    ttcAudioBassDb: 0,
    ttcAudioBassHz: 80,
    ttcAudioClarityDb: 0,
    ttcAudioClarityHz: 3000,
    ttcAudioTrebleLevel: 2,
    ttcAudioWidthDb: 0,
    ttcBestAudioStream: true
  };
  // Choices offered in the menus.
  var CHOICES = {
    ttcAudioPreampDb: [0, -1, -2, -3, -4, -5, -6, -8, -10, -12],
    ttcAudioBassDb: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15],
    ttcAudioBassHz: [40, 50, 60, 80, 100, 120, 150, 200, 250],
    ttcAudioClarityDb: [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12],
    ttcAudioClarityHz: [1000, 1500, 2000, 2500, 3000, 3500, 4000, 5000, 6000,
                        8000],
    ttcAudioTrebleLevel: [0, 1, 2, 3, 4, 5, 6],
    ttcAudioWidthDb: [0, 1, 2, 3, 4, 5, 6, 8, 10, 12]
  };

  function formatDb(value) {
    if (value <= TREBLE_OFF) return 'Désactivé';
    return (value > 0 ? '+' : '') + String(value).replace('.', ',') + ' dB';
  }
  function formatLevel(value) {
    return value === 0 ? 'Désactivé' : '+' + value;
  }
  function formatHz(value) {
    return value >= 1000 ? String(value / 1000).replace('.', ',') + ' kHz' :
                           value + ' Hz';
  }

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
    // Defaults changed: reset the audio settings once to the new ones.
    var reset = !(Number(config.ttcAudioDefaultsVersion) >= DEFAULTS_VERSION);
    for (var key in DEFAULTS) {
      if (config[key] === undefined || (reset && key !== KEYS.bestStream)) {
        config[key] = DEFAULTS[key];
        changed = true;
      }
    }
    if (reset) {
      config.ttcAudioDefaultsVersion = DEFAULTS_VERSION;
      changed = true;
    }
    if (changed) {
      try {
        window.localStorage[CONFIG_KEY] = JSON.stringify(config);
      } catch (e) {}
    }
  })();

  function number(config, key) {
    var value = Number(config[key]);
    return isFinite(value) ? value : DEFAULTS[key];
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
      number(config, KEYS.preampDb),
      number(config, KEYS.bassDb),
      number(config, KEYS.bassHz),
      number(config, KEYS.clarityDb),
      number(config, KEYS.clarityHz),
      TREBLE_LEVEL_DB[Math.max(0, Math.min(6, Math.round(
          number(config, KEYS.trebleLevel))))],
      TREBLE_HZ,
      number(config, KEYS.widthDb)
    ];
    var signature = settings.join(',');
    if (signature === lastApplied) return;
    var bridge = window.h5vcc && window.h5vcc.tizentube;
    if (!bridge || typeof bridge.SetAudioEnhancement !== 'function') return;
    try {
      bridge.SetAudioEnhancement.apply(bridge, settings);
      lastApplied = signature;
      console.info('[TizenTube audio] settings sent: ' + signature);
    } catch (e) {
      console.warn('TizenTube audio enhancement:', e);
    }
  }
  applySettings();
  // The userscript writes its configuration to localStorage when a choice is
  // made in its menus; pick changes up from there.
  setInterval(applySettings, 1000);

  function valueMenu(header, key, format, description) {
    var config = readConfig() || DEFAULTS;
    var options = [];
    var values = CHOICES[key];
    for (var i = 0; i < values.length; i++) {
      options.push({name: format(values[i]), key: key, value: values[i]});
    }
    return {
      name: header + ' : ' + format(number(config, key)),
      subtitle: description,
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
            valueMenu('Préampli', KEYS.preampDb, formatDb,
                      'Baisse le niveau d\'entrée pour laisser de la marge ' +
                      'aux renforcements (limiteur à -1 dBFS)'),
            valueMenu('Basses, gain', KEYS.bassDb, formatDb,
                      'Low shelf : gain sous la fréquence de coupure'),
            valueMenu('Basses, fréquence', KEYS.bassHz, formatHz,
                      'Fréquence de coupure du low shelf (gain à moitié)'),
            valueMenu('Clarté, gain', KEYS.clarityDb, formatDb,
                      'Filtre en cloche (Q 0,7) sur le haut-médium'),
            valueMenu('Clarté, fréquence', KEYS.clarityHz, formatHz,
                      'Fréquence centrale du filtre en cloche'),
            valueMenu('Aigus recréés', KEYS.trebleLevel, formatLevel,
                      'Recrée les aigus coupés par la compression, ' +
                      'comme le DSEE de Sony (+1 = léger, +6 = fort)'),
            valueMenu('Largeur stéréo', KEYS.widthDb, formatDb,
                      'Gain sur le signal latéral (G-D), stéréo uniquement')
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
            summary: {runs: [{text: 'Préampli, basses, clarté, aigus, largeur stéréo (dB, Hz)'}]},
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
        list.items[i].compactLinkRenderer.serviceEndpoint = {
          commandExecutorCommand: {commands: [audioMenu()]}};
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

  // Menu labels show the current values, so the menu must be rebuilt every
  // time it is shown. The userscript renders OPTIONS_SHOW menus from the
  // options they carry and keeps the rendered popup on a stack, so:
  //  - every OPTIONS_SHOW of the audio menu that goes through
  //    resolveCommand() gets fresh options;
  //  - after a value is picked in a submenu, instead of re-rendering the
  //    submenu, go back to the audio menu and refresh it in place, with the
  //    focus on the setting that was changed.
  var MENU_ID = 'ttc-audio-settings';
  var SUBMENU_PREFIX = 'ttc-audio-ttcAudio';

  function freshMenuCommand(update, selectedIndex) {
    var command = audioMenu();
    command.customAction.parameters.update = update;
    command.customAction.parameters.selectedIndex = selectedIndex || 0;
    return command;
  }

  function refreshMenuCommands(command) {
    if (!command) return;
    var action = command.customAction;
    if (action && action.action === 'OPTIONS_SHOW' && action.parameters &&
        action.parameters.menuId === MENU_ID) {
      action.parameters.options = audioMenu().customAction.parameters.options;
    }
    var executor = command.commandExecutorCommand;
    if (executor && Array.isArray(executor.commands)) {
      executor.commands.forEach(refreshMenuCommands);
    }
  }

  // Index of the parent menu option that opens |submenuId|.
  function optionIndex(submenuId) {
    var options = audioMenu().customAction.parameters.options;
    for (var i = 0; i < options.length; i++) {
      if (options[i].menuId === submenuId) return i;
    }
    return 0;
  }

  function hookResolveCommand() {
    var apps = window._yttv;
    if (!apps) return;
    for (var name in apps) {
      var app = apps[name];
      var instance = app && app.instance;
      if (!instance || typeof instance.resolveCommand !== 'function') continue;
      // Stay the outermost hook, so that the userscript's own hook (which
      // handles custom actions without passing them on) runs after this one.
      if (instance.resolveCommand.ttcAudioHooked) return;
      var original = instance.resolveCommand;
      var hooked = function(command, options) {
        var self = this;
        try {
          addPlayerShortcut(command);
          refreshMenuCommands(command);
          var popup = command && command.openPopupAction;
          if (popup && popup.updateAction && typeof popup.uniqueId === 'string' &&
              popup.uniqueId.indexOf(SUBMENU_PREFIX) === 0) {
            // A value was just picked: its setting is already stored.
            applySettings();
            var selected = optionIndex(popup.uniqueId);
            original.call(self, {signalAction: {signal: 'POPUP_BACK'}}, options);
            setTimeout(function() {
              original.call(self, freshMenuCommand(true, selected), options);
            }, 0);
            return true;
          }
        } catch (e) {
          console.warn('[TizenTube audio] menu hook:', e);
        }
        return original.apply(this, arguments);
      };
      hooked.ttcAudioHooked = true;
      instance.resolveCommand = hooked;
      return;
    }
  }
  setInterval(hookResolveCommand, 500);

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
