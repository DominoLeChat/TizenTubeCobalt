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

// Adds a "Sound enhancement" entry to the YouTube settings page, right
// below the "TizenTube Settings" entry, and forwards the chosen values to
// h5vcc.tizentube.SetAudioEnhancement() (see
// starboard/shared/starboard/player/filter/audio_enhancer.h).
//
// The menu works like a small Viper4Android: presets, a 10-band equalizer,
// three bass modes, clarity and DSEE-like treble restoration, compressor,
// volume normalization, stereo width and headphone crossfeed, preamp and
// output gain, all in dB and Hz.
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
//
// Labels are in English, or in French when YouTube's interface is in French
// (see uiLanguage()): each label is an L('English', 'French') pair, turned
// into text by tr() when a menu is built.
inline constexpr char kTizenTubeAudioSettingsScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcAudioSettings) return;
  window.__ttcAudioSettings = true;

  // Captured before anything wraps it, so that reading the configuration
  // doesn't go through the userscript's JSON.parse() hooks.
  var nativeParse = JSON.parse;
  var CONFIG_KEY = 'ytaf-configuration';
  var ENABLED = 'ttcAudioEnabled';
  var BEST_STREAM = 'ttcBestAudioStream';
  var EQ_HZ = [31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000];
  function eqKey(band) { return 'ttcAudioEq' + EQ_HZ[band]; }

  // The language of YouTube's interface: yt.config_.HL once the page has it,
  // else the hl in the PREF cookie (what YouTube's language setting stores),
  // else the page or device language.
  function uiLanguage() {
    try {
      if (window.yt && window.yt.config_ && window.yt.config_.HL) {
        return String(window.yt.config_.HL);
      }
      var doc = window.document;
      var m = doc && /(?:^|;\s*)PREF=[^;]*\bhl=([A-Za-z_-]+)/.exec(
          doc.cookie || '');
      if (m) return m[1];
      return (doc && doc.documentElement && doc.documentElement.lang) ||
             (window.navigator && window.navigator.language) || 'en';
    } catch (e) {
      return 'en';
    }
  }
  function isFrench() { return /^fr\b/i.test(uiLanguage()); }
  function L(en, fr) { return {en: en, fr: fr}; }
  function tr(text) {
    if (!text || typeof text !== 'object') return text;
    return isFrench() ? text.fr : text.en;
  }

  var TREBLE_OFF = -60;
  var AGC_OFF = -100;
  // Treble restoration, DSEE style: a single level from 0 (off) to +6, each
  // step 3 dB more regenerated treble above a fixed 10 kHz.
  var TREBLE_LEVEL_DB = [TREBLE_OFF, -24, -21, -18, -15, -12, -9];
  var TREBLE_HZ = 10000;
  var OFF = L('Off', 'Désactivé');
  var BASS_MODES = [L('Natural', 'Naturel'), L('Dynamic', 'Dynamique'),
                    L('Psychoacoustic', 'Psychoacoustique')];
  var STRENGTHS = [OFF, L('Light', 'Léger'), L('Medium', 'Moyen'),
                   L('Strong', 'Fort')];
  var CROSSFEEDS = [OFF, L('Meier (light)', 'Meier (léger)'),
                    L('Chu Moy (medium)', 'Chu Moy (moyen)'),
                    L('bs2b (strong)', 'bs2b (fort)')];

  // Neutral defaults that suit any device: every boost at 0 dB, preamp at
  // -1 dB for headroom, a light treble restoration and the neural upscaler
  // on medium. Everything else is left to the user.
  var DEFAULTS = {
    ttcAudioEnabled: true,
    ttcBestAudioStream: true,
    ttcAudioPreampDb: -1,
    ttcAudioBassMode: 0,
    ttcAudioBassDb: 0,
    ttcAudioBassHz: 80,
    ttcAudioClarityDb: 0,
    ttcAudioClarityHz: 3000,
    ttcAudioTrebleLevel: 2,
    ttcAudioCompThresholdDb: -20,
    ttcAudioCompRatio: 1,
    ttcAudioAgcTargetDb: AGC_OFF,
    ttcAudioAgcMaxGainDb: 12,
    ttcAudioWidthDb: 0,
    ttcAudioCrossfeed: 0,
    ttcAudioOutputDb: 0,
    // Neural audio upscaler, medium; the Aphex-like exciter is there to
    // try, off by default. The BBE-like Sonic is no longer offered.
    ttcAudioUpscaler: 2,
    ttcAudioSonic: 0,
    ttcAudioExciter: 0,
    // Home screen recommendations (tizentube_launcher_script.h).
    ttcLauncherRecommendations: true,
    // "Picture cleanup": compression artifact removal,
    // 0 off, 1 light, 2 medium, 3 strong. Off by default since 2.6.5
    // (it crashed on Android 14 and lags above 1080p30 on Apple TV).
    ttcVideoCleanup: 0,
    // Update channel, 'stable' or 'beta' (tizentube_updates_script.h).
    ttcUpdateChannel: 'stable'
  };
  for (var band = 0; band < EQ_HZ.length; band++) DEFAULTS[eqKey(band)] = 0;
  // Configurations older than this are reset once to the defaults above.
  // 4 (v2.5.0): everyone on v2.4.0 or older goes back to the neutral preset
  // with the upscaler on medium, the exciter off and the preamp at -1 dB.
  var RESET_BELOW_VERSION = 4;
  var DEFAULTS_VERSION = 4;

  function range(from, to, step) {
    var values = [];
    for (var v = from; step > 0 ? v <= to : v >= to; v += step) {
      values.push(v);
    }
    return values;
  }
  var EQ_CHOICES = range(12, -12, -1);

  // Presets: values for every setting they name; the others keep theirs.
  function eq(gains) {
    var values = {};
    for (var i = 0; i < EQ_HZ.length; i++) values[eqKey(i)] = gains[i];
    return values;
  }
  function preset(name, description, gains, values) {
    var all = eq(gains);
    var base = {
      ttcAudioPreampDb: 0, ttcAudioBassMode: 0, ttcAudioBassDb: 0,
      ttcAudioBassHz: 80, ttcAudioClarityDb: 0, ttcAudioClarityHz: 3000,
      ttcAudioTrebleLevel: 2, ttcAudioCompRatio: 1,
      ttcAudioCompThresholdDb: -20, ttcAudioAgcTargetDb: AGC_OFF,
      ttcAudioAgcMaxGainDb: 12, ttcAudioWidthDb: 0, ttcAudioCrossfeed: 0
    };
    for (var key in base) all[key] = base[key];
    for (var k in values) all[k] = values[k];
    return {name: name, description: description, values: all};
  }
  var PRESETS = [
    preset(L('Neutral', 'Neutre'),
           L('Everything at 0 dB, preamp -1 dB, treble restoration +2',
             'Tout à 0 dB, préampli -1 dB, aigus recréés +2'),
           [0, 0, 0, 0, 0, 0, 0, 0, 0, 0], {ttcAudioPreampDb: -1}),
    preset(L('Deep bass', 'Basses profondes'),
           L('Dynamic bass +9 dB below 80 Hz, without clipping',
             'Basses dynamiques +9 dB sous 80 Hz, sans saturer'),
           [0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
           {ttcAudioBassMode: 1, ttcAudioBassDb: 9, ttcAudioPreampDb: -3}),
    preset(L('Music', 'Musique'),
           L('V-shaped curve, bass and treble forward, wider stereo',
             'Courbe en V, basses et aigus en avant, stéréo élargie'),
           [3, 3, 2, 0, -1, -1, 0, 2, 3, 3],
           {ttcAudioPreampDb: -4, ttcAudioBassMode: 1, ttcAudioBassDb: 4,
            ttcAudioBassHz: 60, ttcAudioTrebleLevel: 3, ttcAudioWidthDb: 2}),
    preset(L('Voice and podcasts', 'Voix et podcasts'),
           L('Clearer voices, steady level from one video to the next',
             'Voix plus nettes, niveau régulier entre les vidéos'),
           [-4, -3, -2, 0, 1, 2, 3, 2, 1, 0],
           {ttcAudioClarityDb: 3, ttcAudioCompThresholdDb: -24,
            ttcAudioCompRatio: 3, ttcAudioAgcTargetDb: -20,
            ttcAudioAgcMaxGainDb: 9}),
    preset(L('Cinema', 'Cinéma'),
           L('Stronger bass and dialogue, original dynamics',
             'Basses et dialogues renforcés, dynamique d\'origine'),
           [2, 2, 1, 0, 0, 1, 2, 1, 1, 1],
           {ttcAudioPreampDb: -3, ttcAudioBassMode: 1, ttcAudioBassDb: 5,
            ttcAudioClarityDb: 2, ttcAudioWidthDb: 2}),
    preset(L('Night mode', 'Mode nuit'),
           L('Smaller volume swings: quieter explosions, audible voices',
             'Écarts de volume réduits : explosions moins fortes, voix ' +
                 'audibles'),
           [-3, -2, 0, 0, 0, 1, 2, 1, 0, 0],
           {ttcAudioClarityDb: 3, ttcAudioCompThresholdDb: -30,
            ttcAudioCompRatio: 4, ttcAudioAgcTargetDb: -20,
            ttcAudioAgcMaxGainDb: 12}),
    preset(L('Small speakers (TV)', 'Petits haut-parleurs (TV)'),
           L('Psychoacoustic bass: you hear bass the speaker cannot ' +
                 'reproduce',
             'Basses psychoacoustiques : on entend des basses que le ' +
                 'haut-parleur ne peut pas reproduire'),
           [-12, -6, 0, 0, 0, 0, 1, 1, 0, 0],
           {ttcAudioBassMode: 2, ttcAudioBassDb: 9, ttcAudioBassHz: 120,
            ttcAudioClarityDb: 2, ttcAudioCompThresholdDb: -20,
            ttcAudioCompRatio: 2, ttcAudioAgcTargetDb: -18,
            ttcAudioAgcMaxGainDb: 6}),
    preset(L('Headphones', 'Casque'),
           L('bs2b crossfeed (less fatigue), psychoacoustic bass',
             'Crossfeed bs2b (moins de fatigue), basses psychoacoustiques'),
           [1, 1, 0, 0, 0, 0, 0, 1, 1, 1],
           {ttcAudioPreampDb: -2, ttcAudioBassMode: 2, ttcAudioBassDb: 6,
            ttcAudioTrebleLevel: 3, ttcAudioCrossfeed: 3})
  ];

  function readConfig() {
    try {
      var config = nativeParse(window.localStorage[CONFIG_KEY]);
      return config && typeof config === 'object' ? config : null;
    } catch (e) {
      return null;
    }
  }

  // Give every setting a value, so that the menus show a selected value and
  // switching the enhancement on does something right away.
  (function seedDefaults() {
    var config = readConfig() || {};
    var changed = false;
    var version = Number(config.ttcAudioDefaultsVersion) || 0;
    var reset = version < RESET_BELOW_VERSION;
    for (var key in DEFAULTS) {
      if (config[key] === undefined || (reset && key !== BEST_STREAM)) {
        config[key] = DEFAULTS[key];
        changed = true;
      }
    }
    if (version < DEFAULTS_VERSION) {
      config.ttcAudioDefaultsVersion = DEFAULTS_VERSION;
      changed = true;
    }
    // Turned off once for everyone at the update to 2.6.5; a later choice
    // is kept.
    if (!config.ttcVideoCleanupOffReset) {
      config.ttcVideoCleanup = 0;
      config.ttcVideoCleanupOffReset = true;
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

  // The values in the order of AudioEnhancerSettings::FromValues().
  function engineValues(config) {
    var values = [config[ENABLED] === true ? 1 : 0,
                  number(config, 'ttcAudioPreampDb')];
    for (var i = 0; i < EQ_HZ.length; i++) {
      values.push(number(config, eqKey(i)));
    }
    var treble = Math.max(0, Math.min(6, Math.round(
        number(config, 'ttcAudioTrebleLevel'))));
    return values.concat([
      number(config, 'ttcAudioBassMode'),
      number(config, 'ttcAudioBassDb'),
      number(config, 'ttcAudioBassHz'),
      number(config, 'ttcAudioClarityDb'),
      number(config, 'ttcAudioClarityHz'),
      TREBLE_LEVEL_DB[treble],
      TREBLE_HZ,
      number(config, 'ttcAudioCompThresholdDb'),
      number(config, 'ttcAudioCompRatio'),
      number(config, 'ttcAudioAgcTargetDb'),
      number(config, 'ttcAudioAgcMaxGainDb'),
      number(config, 'ttcAudioWidthDb'),
      number(config, 'ttcAudioCrossfeed'),
      number(config, 'ttcAudioOutputDb'),
      number(config, 'ttcAudioUpscaler'),
      // Sonic (BBE-like) removed from the menu at the owner's request: always
      // off, whatever an older configuration stored.
      0,
      number(config, 'ttcAudioExciter')
    ]);
  }

  // "Picture cleanup": only where the app can filter the decoded frames
  // (Apple TV, Android TV). Builds before 2.6 only had it on Apple TV,
  // where the video upscaler is supported.
  var VIDEO_CLEANUP = 'ttcVideoCleanup';
  var CLEANUP_LEVELS = STRENGTHS;
  function videoCleanupSupported() {
    var bridge = window.h5vcc && window.h5vcc.tizentube;
    try {
      if (!bridge || typeof bridge.SetVideoCleanup !== 'function') {
        return false;
      }
      if (typeof bridge.IsVideoCleanupSupported === 'function') {
        return bridge.IsVideoCleanupSupported() === true;
      }
      return typeof bridge.IsVideoUpscaleSupported === 'function' &&
             bridge.IsVideoUpscaleSupported() === true;
    } catch (e) {
      return false;
    }
  }
  function cleanupLevel(config) {
    return Math.max(0, Math.min(3, Math.round(number(config,
                                                     VIDEO_CLEANUP))));
  }
  var lastCleanup = null;
  function applyVideoCleanup(config) {
    var level = cleanupLevel(config);
    if (level === lastCleanup || !videoCleanupSupported()) return;
    try {
      window.h5vcc.tizentube.SetVideoCleanup(level);
      lastCleanup = level;
      console.info('[TizenTube video] cleanup level ' + level);
    } catch (e) {
      console.warn('TizenTube video cleanup:', e);
    }
  }

  var lastRaw = null;
  var lastApplied = null;
  function applySettings() {
    var raw = window.localStorage[CONFIG_KEY];
    if (raw === lastRaw && lastApplied !== null) return;
    lastRaw = raw;
    applyVideoCleanup(readConfig() || DEFAULTS);
    var values = engineValues(readConfig() || DEFAULTS);
    var signature = values.join(',');
    if (signature === lastApplied) return;
    var bridge = window.h5vcc && window.h5vcc.tizentube;
    if (!bridge || typeof bridge.SetAudioEnhancement !== 'function') return;
    try {
      bridge.SetAudioEnhancement(values);
      lastApplied = signature;
      console.info('[TizenTube audio] settings sent: ' + signature);
    } catch (e) {
      lastRaw = null;
      console.warn('TizenTube audio enhancement:', e);
    }
  }
  applySettings();
  // The userscript writes its configuration to localStorage when a choice is
  // made in its menus; pick changes up from there.
  setInterval(applySettings, 1000);

  // Formatting: decimal comma in French, decimal point in English.
  function decimal(value) {
    return isFrench() ? String(value).replace('.', ',') : String(value);
  }
  function formatDb(value) {
    return (value > 0 ? '+' : '') + decimal(value) + ' dB';
  }
  function formatCut(value) { return value === 0 ? '0 dB' : formatDb(value); }
  function formatBoost(value) {
    return value === 0 ? tr(OFF) : formatDb(value);
  }
  function formatHz(value) {
    return value >= 1000 ? decimal(value / 1000) + ' kHz' : value + ' Hz';
  }
  function formatLevel(value) {
    return value === 0 ? tr(OFF) : '+' + value;
  }
  function formatRatio(value) {
    return value <= 1 ? tr(OFF) : decimal(value) + ':1';
  }
  function formatThreshold(value) { return decimal(value) + ' dBFS'; }
  function formatTarget(value) {
    return value < -30 ? tr(L('Off', 'Désactivée')) : decimal(value) + ' dBFS';
  }
  function formatName(names) {
    return function(value) {
      return names[value] ? tr(names[value]) : String(value);
    };
  }

  // Menus. The userscript renders OPTIONS_SHOW menus: an option with "key"
  // and "value" is a radio button, one with only "value" a checkbox, one with
  // "value: null" opens the submenu in its "options", and a
  // compactLinkRenderer is shown as is.
  var MENU_ID = 'ttc-audio-settings';
  var VALUE_MENU_PREFIX = 'ttc-audio-v-';
  var ACTION = 'TTC_AUDIO';

  function valueMenu(config, header, key, values, format, description) {
    header = tr(header);
    var options = [];
    for (var i = 0; i < values.length; i++) {
      options.push({name: format(values[i]), key: key, value: values[i]});
    }
    return {
      name: header + (isFrench() ? ' : ' : ': ') +
          format(number(config, key)),
      subtitle: tr(description),
      value: null,
      menuId: VALUE_MENU_PREFIX + key,
      menuHeader: header,
      options: options
    };
  }

  function submenu(name, subtitle, id, options) {
    name = tr(name);
    return {
      name: name,
      subtitle: tr(subtitle),
      value: null,
      menuId: 'ttc-audio-m-' + id,
      menuHeader: name,
      options: options
    };
  }

  function actionItem(title, subtitle, checked, parameters) {
    var item = {
      compactLinkRenderer: {
        title: {simpleText: tr(title)},
        serviceEndpoint: {commandExecutorCommand: {commands: [
            {customAction: {action: ACTION, parameters: parameters}}]}}
      }
    };
    if (subtitle) {
      item.compactLinkRenderer.subtitle = {simpleText: tr(subtitle)};
    }
    if (checked !== null) {
      item.compactLinkRenderer.secondaryIcon = {iconType: checked ?
          'RADIO_BUTTON_CHECKED' : 'RADIO_BUTTON_UNCHECKED'};
    }
    return item;
  }

  function matchesPreset(config, p) {
    for (var key in p.values) {
      if (number(config, key) !== p.values[key]) return false;
    }
    return true;
  }
  function currentPreset(config) {
    for (var i = 0; i < PRESETS.length; i++) {
      if (matchesPreset(config, PRESETS[i])) return tr(PRESETS[i].name);
    }
    return tr(L('Custom', 'Personnalisé'));
  }

  function presetsMenu(config) {
    var options = [];
    for (var i = 0; i < PRESETS.length; i++) {
      options.push(actionItem(PRESETS[i].name, PRESETS[i].description,
                              matchesPreset(config, PRESETS[i]),
                              {preset: i}));
    }
    return submenu(L('Presets', 'Préréglages'),
                   L('A starting point, every setting can still be adjusted',
                     'Point de départ, chaque réglage reste ajustable ensuite'),
                   'presets', options);
  }

  function equalizerMenu(config) {
    var options = [actionItem(L('Reset to flat', 'Remettre à plat'),
                              L('All bands at 0 dB', 'Toutes les bandes à 0 dB'),
                              null, {flatEq: true})];
    for (var i = 0; i < EQ_HZ.length; i++) {
      options.push(valueMenu(config, formatHz(EQ_HZ[i]), eqKey(i), EQ_CHOICES,
                             formatCut,
                             i === 0 ? L('Deep bass (cinema, electronic)',
                                         'Grave profond (cinéma, électro)') :
                             i === EQ_HZ.length - 1 ? L('Air, sparkle',
                                                        'Air, brillance') :
                             L('Peaking filter, one octave wide',
                               'Filtre en cloche, une octave de large')));
    }
    return submenu(L('10-band equalizer', 'Égaliseur 10 bandes'),
                   L('31 Hz to 16 kHz, -12 to +12 dB per band',
                     '31 Hz à 16 kHz, de -12 à +12 dB par bande'), 'eq',
                   options);
  }

  function bassMenu(config) {
    return submenu(L('Bass', 'Basses'),
                   L('Natural, dynamic or psychoacoustic',
                     'Naturel, dynamique ou psychoacoustique'), 'bass', [
      valueMenu(config, 'Mode', 'ttcAudioBassMode', [0, 1, 2],
                formatName(BASS_MODES),
                L('Natural: low shelf. Dynamic: holds back when the bass ' +
                  'is already strong. Psychoacoustic: adds harmonics, for ' +
                  'small speakers',
                  'Naturel : low shelf. Dynamique : se retient quand les ' +
                  'basses sont déjà fortes. Psychoacoustique : ajoute des ' +
                  'harmoniques, pour les petits haut-parleurs')),
      valueMenu(config, 'Gain', 'ttcAudioBassDb', range(0, 18, 1),
                formatBoost, L('Boost below the chosen frequency',
                               'Renforcement sous la fréquence choisie')),
      valueMenu(config, L('Frequency', 'Fréquence'), 'ttcAudioBassHz',
                [40, 50, 60, 80, 100, 120, 150, 200, 250], formatHz,
                L('Cutoff frequency of the boost',
                  'Fréquence de coupure du renforcement'))
    ]);
  }

  function clarityMenu(config) {
    var CLARITY = L('Clarity', 'Clarté');
    return submenu(CLARITY, L('Voice presence', 'Présence des voix'),
                   'clarity', [
      valueMenu(config, CLARITY, 'ttcAudioClarityDb', range(0, 12, 1),
                formatBoost, L('Wide peaking filter (Q 0.7) on the ' +
                               'upper mids',
                               'Filtre en cloche large (Q 0,7) sur le ' +
                               'haut-médium')),
      valueMenu(config, L('Clarity frequency', 'Fréquence de clarté'),
                'ttcAudioClarityHz',
                [1000, 1500, 2000, 2500, 3000, 3500, 4000, 5000, 6000, 8000],
                formatHz, L('Center frequency of the filter',
                            'Fréquence centrale du filtre'))
    ]);
  }

  function restorationMenu(config) {
    return submenu(L('Compressed audio restoration',
                     'Restauration du son compressé'),
                   L('Audio upscaler (AI), treble restoration, Exciter',
                     'Upscaler audio (IA), aigus recréés, Exciter'),
                   'restoration', [
      valueMenu(config, L('Audio upscaler (AI)', 'Upscaler audio (IA)'),
                'ttcAudioUpscaler', [0, 1, 2, 3], formatName(STRENGTHS),
                L('Small on-device neural network: fills in the treble ' +
                  'hollowed out by compression (the metallic, robotic ' +
                  'sound) and rebuilds what it cuts. Delays the sound by ' +
                  '21 ms',
                  'Petit réseau de neurones local : rebouche les aigus ' +
                  'creusés par la compression (le son métallique, ' +
                  'robotique) et reconstruit ceux qu\'elle coupe. Retarde ' +
                  'le son de 21 ms')),
      valueMenu(config, L('Treble restoration', 'Aigus recréés'),
                'ttcAudioTrebleLevel', range(0, 6, 1), formatLevel,
                L('Recreates the treble cut by compression, like Sony\'s ' +
                  'DSEE (+1 = light, +6 = strong)',
                  'Recrée les aigus coupés par la compression, comme le ' +
                  'DSEE de Sony (+1 = léger, +6 = fort)')),
      valueMenu(config, L('Exciter (Aphex style)', 'Exciter (type Aphex)'),
                'ttcAudioExciter', [0, 1, 2, 3], formatName(STRENGTHS),
                L('Adds subtle harmonics above 5 kHz: presence and air',
                  'Ajoute des harmoniques discrètes au-dessus de 5 kHz : ' +
                  'présence et air'))
    ]);
  }

  function dynamicsMenu(config) {
    return submenu(L('Dynamics', 'Dynamique'),
                   L('Compressor and volume normalization',
                     'Compresseur et normalisation du volume'),
                   'dynamics', [
      valueMenu(config, L('Compressor, ratio', 'Compresseur, taux'),
                'ttcAudioCompRatio', [1, 1.5, 2, 3, 4, 6, 8, 10], formatRatio,
                L('Narrows the gap between loud and quiet passages ' +
                  '(automatic makeup gain)',
                  'Réduit l\'écart entre passages forts et faibles ' +
                  '(gain de compensation automatique)')),
      valueMenu(config, L('Compressor, threshold', 'Compresseur, seuil'),
                'ttcAudioCompThresholdDb',
                [-6, -10, -12, -15, -18, -20, -24, -30, -36, -40],
                formatThreshold, L('Peak level above which it acts',
                                   'Niveau crête au-dessus duquel il agit')),
      valueMenu(config, L('Volume normalization', 'Normalisation du volume'),
                'ttcAudioAgcTargetDb',
                [AGC_OFF, -30, -27, -24, -23, -20, -18, -16, -14, -12],
                formatTarget,
                L('Slowly brings every video to the same average level ' +
                  '(-23 dBFS ≈ TV standard, -14 dBFS ≈ streaming music)',
                  'Amène chaque vidéo au même niveau moyen, lentement ' +
                  '(-23 dBFS ≈ norme TV, -14 dBFS ≈ musique en ligne)')),
      valueMenu(config, L('Normalization, max gain',
                          'Normalisation, gain max'),
                'ttcAudioAgcMaxGainDb', range(0, 18, 3), formatBoost,
                L('Limits the gain added to very quiet videos',
                  'Limite le gain ajouté aux vidéos très faibles'))
    ]);
  }

  function spaceMenu(config) {
    return submenu(L('Spatial', 'Spatialisation'),
                   L('Stereo width, headphone crossfeed',
                     'Largeur stéréo, crossfeed casque'),
                   'space', [
      valueMenu(config, L('Stereo width', 'Largeur stéréo'),
                'ttcAudioWidthDb', range(0, 12, 1), formatBoost,
                L('Gain on the side signal (L-R)',
                  'Gain sur le signal latéral (G-D)')),
      valueMenu(config, L('Headphone crossfeed', 'Crossfeed casque'),
                'ttcAudioCrossfeed', [0, 1, 2, 3], formatName(CROSSFEEDS),
                L('Blends a little of each ear into the other, like ' +
                  'speakers: less fatigue on headphones',
                  'Mélange un peu de chaque oreille dans l\'autre, comme ' +
                  'des enceintes : moins de fatigue au casque'))
    ]);
  }

  function levelsMenu(config) {
    return submenu(L('Levels', 'Niveaux'),
                   L('Preamp and output gain', 'Préampli et gain de sortie'),
                   'levels', [
      valueMenu(config, L('Preamp', 'Préampli'), 'ttcAudioPreampDb',
                range(0, -12, -1), formatCut,
                L('Lowers the input to leave headroom for the boosts',
                  'Baisse l\'entrée pour laisser de la marge ' +
                  'aux renforcements')),
      valueMenu(config, L('Output gain', 'Gain de sortie'), 'ttcAudioOutputDb',
                range(-12, 12, 1), formatCut,
                L('After all effects, limiter at -1 dBFS',
                  'Après tous les effets, limiteur à -1 dBFS'))
    ]);
  }

  function audioOptions() {
    var config = readConfig() || DEFAULTS;
    return [
      {
        name: tr(L('Enable sound enhancement',
                   'Activer l\'amélioration du son')),
        subtitle: tr(L('No effect in Dolby passthrough (AC-3/E-AC-3)',
                       'Sans effet en passthrough Dolby (AC-3/E-AC-3)')),
        value: ENABLED
      },
      presetsMenu(config),
      restorationMenu(config),
      equalizerMenu(config),
      bassMenu(config),
      clarityMenu(config),
      dynamicsMenu(config),
      spaceMenu(config),
      levelsMenu(config),
      {
        name: tr(L('Always the best audio stream',
                   'Toujours le meilleur flux audio')),
        subtitle: tr(L('Drops the lower-bitrate audio streams',
                       'Écarte les flux audio de plus faible débit')),
        value: BEST_STREAM
      }
    ];
  }

  function menuCommand(menu, update, selectedIndex) {
    return {
      customAction: {
        action: 'OPTIONS_SHOW',
        parameters: {
          options: menu.options,
          selectedIndex: selectedIndex || 0,
          update: update,
          menuId: menu.menuId,
          menuHeader: menu.menuHeader
        }
      }
    };
  }
  function rootMenu() {
    return {menuId: MENU_ID, menuHeader: tr(AUDIO_TITLE),
            options: audioOptions()};
  }
  function audioMenu() { return menuCommand(rootMenu(), false, 0); }
  var AUDIO_TITLE = L('Sound enhancement', 'Amélioration du son');

  // Finds the menu |menuId| in the current menu tree, with its parent and
  // its position in the parent.
  function findMenu(menuId) {
    var stack = [{menu: rootMenu(), parent: null, index: 0}];
    while (stack.length) {
      var entry = stack.pop();
      if (entry.menu.menuId === menuId) return entry;
      var options = entry.menu.options || [];
      for (var i = 0; i < options.length; i++) {
        if (options[i] && options[i].value === null && options[i].options) {
          stack.push({menu: options[i], parent: entry.menu, index: i});
        }
      }
    }
    return null;
  }

  // "Home screen recommendations": the switch read by
  // tizentube_launcher_script.h. Off, the Android TV "TizenTube" channel is
  // emptied. Only shown where that script runs (not on Apple TV, whose Top
  // Shelf always shows the app's static image).
  var LAUNCHER = 'ttcLauncherRecommendations';
  var LAUNCHER_TITLE = L('Home screen recommendations',
                         'Recommandations sur l\'écran d\'accueil');
  function launcherMenu() {
    return menuCommand({
      menuId: 'ttc-launcher-settings',
      menuHeader: tr(LAUNCHER_TITLE),
      options: [
        {
          name: tr(L('Show recommendations', 'Afficher les recommandations')),
          subtitle: tr(L('TizenTube channel on the Android TV home screen',
                         'Chaîne TizenTube sur l\'écran d\'accueil ' +
                             'Android TV')),
          value: LAUNCHER
        }
      ]
    }, false, 0);
  }
  function launcherSettingItem() {
    var config = readConfig() || DEFAULTS;
    var on = config[LAUNCHER] !== false;
    return {
      settingActionRenderer: {
        title: {runs: [{text: tr(LAUNCHER_TITLE)}]},
        summary: {runs: [{text: tr(on ?
            L('TizenTube channel (Android TV): On',
              'Chaîne TizenTube (Android TV) : Activées') :
            L('TizenTube channel (Android TV): Off',
              'Chaîne TizenTube (Android TV) : Désactivées'))}]},
        actionLabel: {runs: [{text: tr(LAUNCHER_TITLE)}]},
        serviceEndpoint: launcherMenu(),
        itemId: 'tizentube_launcher_open_action',
        trackingParams: 'null',
        thumbnail: {thumbnails: [
          {url: 'https://www.gstatic.com/ytlr/img/parent_code.png'}]}
      }
    };
  }

  var CLEANUP_TITLE = L('Picture cleanup', 'Nettoyage de l\'image');
  function cleanupMenu() {
    var config = readConfig() || DEFAULTS;
    var options = [];
    var descriptions = [
      L('The picture as YouTube sends it',
        'L\'image telle que YouTube l\'envoie'),
      L('Subtle: keeps all the grain and fine detail',
        'Discret : garde tout le grain et les détails fins'),
      L('Recommended: removes blocks, shimmering around edges and ' +
            'banding in gradients',
        'Recommandé : enlève les blocs, le fourmillement autour des ' +
            'contours et les dégradés en escalier'),
      L('Maximum: smoother picture, a little less fine detail',
        'Maximum : image plus lisse, quelques détails fins en moins')
    ];
    for (var i = 0; i < CLEANUP_LEVELS.length; i++) {
      options.push({name: tr(CLEANUP_LEVELS[i]), subtitle: tr(descriptions[i]),
                    key: VIDEO_CLEANUP, value: i});
    }
    return menuCommand({
      menuId: 'ttc-video-cleanup',
      menuHeader: tr(CLEANUP_TITLE),
      options: options
    }, false, cleanupLevel(config));
  }
  function cleanupSummary() {
    return tr(CLEANUP_LEVELS[cleanupLevel(readConfig() || DEFAULTS)]);
  }
  function cleanupSettingItem() {
    return {
      settingActionRenderer: {
        title: {runs: [{text: tr(CLEANUP_TITLE)}]},
        summary: {runs: [{text: tr(L('Removes video compression ' +
                                         'artifacts: ',
                                     'Retire les artefacts de compression ' +
                                         'vidéo : ')) +
                                 cleanupSummary()}]},
        actionLabel: {runs: [{text: tr(CLEANUP_TITLE)}]},
        serviceEndpoint: cleanupMenu(),
        itemId: 'tizentube_video_cleanup_open_action',
        trackingParams: 'null',
        thumbnail: {thumbnails: [
          {url: 'https://www.gstatic.com/ytlr/img/parent_code.png'}]}
      }
    };
  }

  function audioCategory() {
    var title = tr(AUDIO_TITLE);
    return {
      settingCategoryCollectionRenderer: {
        categoryId: 'tizentube_audio_category',
        focused: false,
        trackingParams: 'null',
        items: [{
          settingActionRenderer: {
            title: {runs: [{text: title}]},
            summary: {runs: [{text: tr(L(
                'Presets, 10-band equalizer, bass, compressor, ' +
                    'normalization, spatial',
                'Préréglages, égaliseur 10 bandes, basses, compresseur, ' +
                    'normalisation, spatialisation'))}]},
            actionLabel: {runs: [{text: title}]},
            serviceEndpoint: audioMenu(),
            itemId: 'tizentube_audio_open_action',
            trackingParams: 'null',
            thumbnail: {thumbnails: [
              {url: 'https://www.gstatic.com/ytlr/img/parent_code.png'}]}
          }
        }].concat(window.__ttcLauncher ? [launcherSettingItem()] : [])
            .concat(videoCleanupSupported() ? [cleanupSettingItem()] : [])
            .concat(window.__ttcUpdates ? [window.__ttcUpdates.settingItem()] :
                                          [])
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

  // Player shortcut: a "Sound enhancement" item in the player's settings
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
    var subtitle = config[ENABLED] === true ?
        tr(L('On, ', 'Activée, ')) + currentPreset(config) :
        tr(L('Off', 'Désactivée'));
    for (var i = 0; i < list.items.length; i++) {
      // The app may reuse the same popup command: refresh, don't duplicate.
      if (list.items[i] && list.items[i].ttcAudioItem === PLAYER_ITEM_ID) {
        list.items[i].compactLinkRenderer.subtitle = {simpleText: subtitle};
        list.items[i].compactLinkRenderer.serviceEndpoint = {
          commandExecutorCommand: {commands: [audioMenu()]}};
        addCleanupShortcut(list);
        return;
      }
    }
    var item = {
      ttcAudioItem: PLAYER_ITEM_ID,
      compactLinkRenderer: {
        title: {simpleText: tr(AUDIO_TITLE)},
        subtitle: {simpleText: subtitle},
        icon: {iconType: 'VOLUME_UP'},
        secondaryIcon: {iconType: 'CHEVRON_RIGHT'},
        serviceEndpoint: {commandExecutorCommand: {commands: [audioMenu()]}}
      }
    };
    list.items.splice(Math.min(2, list.items.length), 0, item);
    addCleanupShortcut(list);
  }

  // Same, for "Picture cleanup", to compare while watching.
  var CLEANUP_ITEM_ID = 'ttc-video-cleanup-player-item';
  function addCleanupShortcut(list) {
    if (!videoCleanupSupported()) return;
    for (var i = 0; i < list.items.length; i++) {
      if (list.items[i] && list.items[i].ttcAudioItem === CLEANUP_ITEM_ID) {
        list.items[i].compactLinkRenderer.subtitle =
            {simpleText: cleanupSummary()};
        list.items[i].compactLinkRenderer.serviceEndpoint = {
          commandExecutorCommand: {commands: [cleanupMenu()]}};
        return;
      }
    }
    var position = 0;
    for (var j = 0; j < list.items.length; j++) {
      if (list.items[j] && list.items[j].ttcAudioItem === PLAYER_ITEM_ID) {
        position = j + 1;
      }
    }
    list.items.splice(position || Math.min(3, list.items.length), 0, {
      ttcAudioItem: CLEANUP_ITEM_ID,
      compactLinkRenderer: {
        title: {simpleText: tr(CLEANUP_TITLE)},
        subtitle: {simpleText: cleanupSummary()},
        icon: {iconType: 'SETTINGS'},
        secondaryIcon: {iconType: 'CHEVRON_RIGHT'},
        serviceEndpoint: {commandExecutorCommand: {commands: [cleanupMenu()]}}
      }
    });
  }

  // Menu labels show the current values, so menus are rebuilt every time
  // they are shown:
  //  - every OPTIONS_SHOW of an audio menu that goes through resolveCommand()
  //    gets fresh options;
  //  - after a value is picked in a value list, instead of re-rendering the
  //    list, go back to the menu it came from and refresh that in place,
  //    with the focus on the setting that was changed.
  function refreshMenuCommands(command) {
    if (!command) return;
    var action = command.customAction;
    if (action && action.action === 'OPTIONS_SHOW' && action.parameters &&
        typeof action.parameters.menuId === 'string' &&
        action.parameters.menuId.indexOf('ttc-audio-') === 0) {
      var found = findMenu(action.parameters.menuId);
      if (found) action.parameters.options = found.menu.options;
    }
    if (action && action.action === 'OPTIONS_SHOW' && action.parameters &&
        window.__ttcUpdates) {
      window.__ttcUpdates.refreshMenu(action.parameters);
    }
    var executor = command.commandExecutorCommand;
    if (executor && Array.isArray(executor.commands)) {
      executor.commands.forEach(refreshMenuCommands);
    }
  }

  function ownAction(command) {
    if (!command) return null;
    if (command.customAction && command.customAction.action === ACTION) {
      return command.customAction.parameters || {};
    }
    var executor = command.commandExecutorCommand;
    if (executor && Array.isArray(executor.commands)) {
      for (var i = 0; i < executor.commands.length; i++) {
        var parameters = ownAction(executor.commands[i]);
        if (parameters) return parameters;
      }
    }
    return null;
  }

  // Stores settings through the userscript, which keeps its own copy of the
  // configuration and would otherwise overwrite them on its next save.
  function store(resolve, values) {
    for (var key in values) {
      var data = {clientSettingEnum: {item: key}};
      if (typeof values[key] === 'boolean') {
        data.boolValue = values[key];
      } else {
        data.stringValue = values[key];
      }
      resolve({setClientSettingEndpoint: {settingDatas: [data]}});
    }
    applySettings();
  }

  function runOwnAction(resolve, parameters) {
    var menuId;
    var selected = 0;
    if (typeof parameters.preset === 'number' && PRESETS[parameters.preset]) {
      var values = {ttcAudioEnabled: true};
      var presetValues = PRESETS[parameters.preset].values;
      for (var key in presetValues) values[key] = presetValues[key];
      store(resolve, values);
      menuId = 'ttc-audio-m-presets';
      selected = parameters.preset;
    } else if (parameters.flatEq) {
      store(resolve, eq([0, 0, 0, 0, 0, 0, 0, 0, 0, 0]));
      menuId = 'ttc-audio-m-eq';
    }
    var found = menuId && findMenu(menuId);
    if (found) resolve(menuCommand(found.menu, true, selected));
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
        var resolve = function(next) {
          return original.call(self, next, options);
        };
        try {
          var parameters = ownAction(command);
          if (parameters) {
            runOwnAction(resolve, parameters);
            return true;
          }
          if (window.__ttcUpdates &&
              window.__ttcUpdates.handleCommand(command)) {
            return true;
          }
          addPlayerShortcut(command);
          refreshMenuCommands(command);
          var popup = command && command.openPopupAction;
          if (popup && popup.updateAction &&
              typeof popup.uniqueId === 'string' &&
              popup.uniqueId.indexOf(VALUE_MENU_PREFIX) === 0) {
            // A value was just picked: its setting is already stored.
            applySettings();
            var found = findMenu(popup.uniqueId);
            if (found && found.parent) {
              resolve({signalAction: {signal: 'POPUP_BACK'}});
              setTimeout(function() {
                // Rebuilt after the change, so its labels are current.
                var parent = findMenu(found.parent.menuId);
                if (parent) {
                  resolve(menuCommand(parent.menu, true, found.index));
                }
              }, 0);
              return true;
            }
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
    if (config[BEST_STREAM] === false) return;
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
