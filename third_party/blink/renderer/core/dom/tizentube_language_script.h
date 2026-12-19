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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_LANGUAGE_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_LANGUAGE_SCRIPT_H_

namespace blink {

// Makes YouTube's interface follow the language of the TV (Android TV system
// language, Apple TV "Language" setting), like the official app does.
//
// youtube.com/tv picks its language (yt.config_.HL) on the server, from the
// PREF cookie ("hl=fr") and otherwise from the Accept-Language header. That
// header did not always match the device, so the interface stayed in English
// until the user picked a language in YouTube's settings (which the TizenTube
// userscript stores as the cookie PREF=hl=xx, see I18N_LANGUAGE there).
//
// Only at the very first launch: once the page has its yt.config_.HL, this
// script compares it with the device language (navigator.language, which
// Cobalt sets from the device), stores that language in the same cookie the
// settings menu stores, and when the page was in another language reloads it
// once (or lets the next launch show it, if a video already plays). Then it records that the first launch
// is done (localStorage "tizentube.autolanguage") and never changes the
// language again: from then on only the user changes it, in YouTube's
// settings. A language already picked by hand (a PREF cookie "hl=xx") is kept
// as it is, and a device language YouTube does not offer changes nothing.
//
// Updating to a build with a new RESET_ID (v2.5) does that first-launch step
// once more, even over a language picked before; then again only the user
// changes it.
//
// It also makes the language picked in YouTube's settings stick (see
// setPrefCookieHl() and hookCookieWrites()), and puts the language that was
// set back if the page ever comes up in another one (keepLanguage()).
//
// From the remote inspector: window.__ttcAutoLanguage.state().
inline constexpr char kTizenTubeLanguageScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcAutoLanguage) return;
  var host = (window.location && window.location.hostname) || '';
  if (!/(^|\.)youtube\.com$/.test(host)) return;

  var STATE_KEY = 'tizentube.autolanguage';
  // Bump to set the device language once more at the next update, even over a
  // language the user picked (Clément asked for it at the update to 2.5).
  var RESET_ID = 'v2.5';
  var RESTORE_GUARD_MS = 10 * 60 * 1000;
  var POLL_MS = 500;
  var MAX_WAIT_MS = 60 * 1000;
  var LOG = '[TizenTube language]';

  // Interface languages offered by YouTube (Settings > Language), as hl codes.
  var SUPPORTED = ['af', 'am', 'ar', 'as', 'az', 'be', 'bg', 'bn', 'bs', 'ca',
    'cs', 'da', 'de', 'el', 'en', 'en-GB', 'en-IN', 'es', 'es-419', 'es-US',
    'et', 'eu', 'fa', 'fi', 'fil', 'fr', 'fr-CA', 'gl', 'gu', 'hi', 'hr', 'hu',
    'hy', 'id', 'is', 'it', 'iw', 'ja', 'ka', 'kk', 'km', 'kn', 'ko', 'ky',
    'lo', 'lt', 'lv', 'mk', 'ml', 'mn', 'mr', 'ms', 'my', 'ne', 'nl', 'no',
    'or', 'pa', 'pl', 'pt', 'pt-PT', 'ro', 'ru', 'si', 'sk', 'sl', 'sq', 'sr',
    'sr-Latn', 'sv', 'sw', 'ta', 'te', 'th', 'tr', 'uk', 'ur', 'uz', 'vi',
    'zh-CN', 'zh-HK', 'zh-TW', 'zu'];
  var supportedByLower = {};
  SUPPORTED.forEach(function(c) { supportedByLower[c.toLowerCase()] = c; });

  // BCP 47 tag of the device ("fr-FR", "zh-Hant-TW", "pt_BR") -> YouTube hl
  // code ("fr", "zh-TW", "pt"), or null when YouTube has no such language.
  function toYoutubeHl(tag) {
    if (!tag || typeof tag !== 'string') return null;
    var parts = tag.replace(/_/g, '-').split('-').filter(Boolean);
    if (!parts.length) return null;
    var lang = parts[0].toLowerCase();
    var script = '';
    var region = '';
    for (var i = 1; i < parts.length; i++) {
      var p = parts[i];
      if (p.length === 4 && !script) script = p.toLowerCase();
      else if ((p.length === 2 || /^[0-9]{3}$/.test(p)) && !region) {
        region = p.toUpperCase();
      }
    }
    if (lang === 'he') lang = 'iw';
    if (lang === 'nb' || lang === 'nn') lang = 'no';
    if (lang === 'tl') lang = 'fil';
    if (lang === 'in') lang = 'id';
    if (lang === 'zh') {
      if (script === 'hant' || region === 'TW' || region === 'MO') {
        return region === 'HK' ? 'zh-HK' : 'zh-TW';
      }
      if (region === 'HK') return script === 'hans' ? 'zh-CN' : 'zh-HK';
      return 'zh-CN';
    }
    if (lang === 'sr' && script === 'latn') return 'sr-Latn';
    if (lang === 'es' && region && region !== 'ES' && region !== 'US') {
      return 'es-419';
    }
    if (lang === 'pt') return region === 'PT' ? 'pt-PT' : 'pt';
    if (lang === 'en' && region === 'AU') return 'en-GB';
    if (region) {
      var full = supportedByLower[(lang + '-' + region).toLowerCase()];
      if (full) return full;
    }
    return supportedByLower[lang] || null;
  }

  function deviceLanguage() {
    var nav = window.navigator || {};
    var langs = nav.languages && nav.languages.length ? nav.languages : [];
    var tag = langs[0] || nav.language || '';
    return {tag: tag, hl: toYoutubeHl(tag)};
  }

  // Native document.cookie accessors (the hook below replaces the property).
  var cookieDesc = null;
  try {
    if (typeof Document !== 'undefined' && Document.prototype) {
      cookieDesc = Object.getOwnPropertyDescriptor(Document.prototype, 'cookie');
    }
  } catch (e) {}
  function readCookies() {
    return String((cookieDesc ? cookieDesc.get.call(document) : document.cookie) || '');
  }
  function writeCookie(v) {
    if (cookieDesc) cookieDesc.set.call(document, v);
    else document.cookie = v;
  }

  // Values of the PREF cookies, in the order the browser lists them.
  function prefValues() {
    var found = [];
    var cookies = readCookies().split(';');
    for (var i = 0; i < cookies.length; i++) {
      var c = cookies[i].replace(/^\s+/, '');
      if (c.indexOf('PREF=') === 0) found.push(c.substring(5));
    }
    return found;
  }

  // hl values of the PREF cookies that hold nothing but "hl=xx": the format
  // the settings menu (before this script) wrote. PREF cookies set by
  // YouTube's servers carry other fields too and are not a choice of the user.
  function plainPrefHls() {
    var found = [];
    prefValues().forEach(function(value) {
      if (value.indexOf('hl=') !== 0 || value.indexOf('&') >= 0) return;
      var hl = value.substring(3);
      try {
        hl = decodeURIComponent(hl);
      } catch (e) {}
      if (hl) found.push(hl);
    });
    return found;
  }

  function parsePref(value, into) {
    String(value || '').split('&').forEach(function(field) {
      if (!field) return;
      var eq = field.indexOf('=');
      var key = eq < 0 ? field : field.substring(0, eq);
      if (!(key in into.map)) into.keys.push(key);
      into.map[key] = eq < 0 ? '' : field.substring(eq + 1);
    });
    return into;
  }

  // Writes the interface language so that it survives a reload and a restart.
  //
  // youtube.com can hold two PREF cookies: one set by its servers for the
  // whole domain (".youtube.com", fields like "f6=...&tz=...") and the
  // "PREF=hl=xx" that the settings menu wrote for www.youtube.com only. The
  // browser sends the older one first and YouTube reads only that one, so
  // the language picked in the settings was ignored whenever the server
  // cookie existed: after the reload the interface came back in the language
  // of Accept-Language (always English on Apple TV before v2.4). So hl goes
  // into both cookies, keeping the server's other fields.
  function setPrefCookieHl(hl) {
    var merged = {keys: [], map: {}};
    prefValues().forEach(function(v) { parsePref(v, merged); });
    if (!('hl' in merged.map)) merged.keys.push('hl');
    merged.map.hl = hl;
    var value = merged.keys.map(function(k) {
      return merged.map[k] === '' ? k : k + '=' + merged.map[k];
    }).join('&');
    var expires = new Date(Date.now());
    expires.setFullYear(expires.getFullYear() + 10);
    var tail = '; expires=' + expires.toUTCString() + '; path=/';
    writeCookie('PREF=' + value + tail + '; domain=.youtube.com');
    writeCookie('PREF=' + value + tail);
    return value;
  }

  // The settings menu (I18N_LANGUAGE in the TizenTube userscript) writes
  // "PREF=hl=xx" through document.cookie: route that through
  // setPrefCookieHl() and remember it as the user's choice.
  function hookCookieWrites() {
    if (!cookieDesc || !cookieDesc.set) return;
    try {
      Object.defineProperty(document, 'cookie', {
        configurable: true,
        enumerable: true,
        get: function() { return cookieDesc.get.call(document); },
        set: function(v) {
          var m = /^\s*PREF=([^;]*)/.exec(String(v));
          var fields = m ? parsePref(m[1], {keys: [], map: {}}) : null;
          // Only the settings menu's own format; YouTube's writes (several
          // fields) go through untouched.
          if (!fields || !fields.map.hl || fields.keys.length !== 1) {
            cookieDesc.set.call(document, v);
            return;
          }
          var hl = fields.map.hl;
          try {
            hl = decodeURIComponent(hl);
          } catch (e) {}
          setPrefCookieHl(hl);
          var state = loadState();
          state.done = true;
          state.reset = RESET_ID;
          state.user = hl;
          state.userAt = Date.now();
          saveState(state);
          // The settings menu reloads the page itself.
          pickedOnThisPage = true;
          last = {result: 'user-choice', hl: hl};
          console.log(LOG, 'language picked in the settings: "' + hl + '"');
        },
      });
    } catch (e) {
      console.warn(LOG, 'cannot watch cookie writes', e);
    }
  }

  function loadState() {
    try {
      return JSON.parse(window.localStorage.getItem(STATE_KEY) || '{}') || {};
    } catch (e) {
      return {};
    }
  }

  function saveState(s) {
    try {
      window.localStorage.setItem(STATE_KEY, JSON.stringify(s));
    } catch (e) {}
  }

  function pageHl() {
    var yt = window.yt;
    var hl = yt && yt.config_ && yt.config_.HL;
    return typeof hl === 'string' && hl ? hl : '';
  }

  function videoPlaying() {
    var videos = document.getElementsByTagName ?
        document.getElementsByTagName('video') : [];
    for (var i = 0; i < videos.length; i++) {
      var v = videos[i];
      if (v && !v.paused && !v.ended) return true;
    }
    return false;
  }

  var last = {result: 'pending'};
  var pickedOnThisPage = false;

  // After the first launch: keep the language that was set (by the user, or
  // at the first launch), never pick a new one. If the page came up in
  // another language anyway (cookie lost because the app was closed before
  // the cookie store was written, or not read), write it again and reload,
  // at most once per 10 minutes.
  function keepLanguage(state) {
    var current = pageHl();
    var plain = plainPrefHls();
    var target = state.user || state.hl || '';
    // A "PREF=hl=xx" written by an older version's settings menu.
    for (var i = 0; i < plain.length; i++) {
      if (plain[i] !== target) {
        target = plain[i];
        state.user = target;
        saveState(state);
        break;
      }
    }
    var info = {result: 'done-before', page: current, kept: target,
                stored: state};
    if (!target || current.toLowerCase() === target.toLowerCase()) return info;
    setPrefCookieHl(target);
    var now = Date.now();
    if (state.restoreHl === target && state.restoreAt &&
        now - state.restoreAt >= 0 && now - state.restoreAt < RESTORE_GUARD_MS) {
      info.result = 'restore-failed';
      return info;
    }
    if (videoPlaying()) {
      info.result = 'restore-next-launch';
      return info;
    }
    state.restoreHl = target;
    state.restoreAt = now;
    saveState(state);
    console.log(LOG, 'page in "' + current + '", restoring "' + target + '"');
    window.location.reload();
    info.result = 'restore';
    return info;
  }

  function decide() {
    var state = loadState();
    if (state.done && state.reset === RESET_ID) return keepLanguage(state);
    // Not done yet (first launch), or done by a build older than RESET_ID:
    // set the device language once, whatever was chosen before.
    var resetting = !!state.done;
    var device = deviceLanguage();
    var current = pageHl();
    var cookies = plainPrefHls();
    var info = {device: device.tag, wanted: device.hl, page: current,
                cookie: cookies.join(',')};
    var done = {done: true, reset: RESET_ID, at: Date.now(),
                device: device.tag, page: current};
    if (resetting) info.reset = RESET_ID;
    if (!device.hl) {
      saveState(done);
      return Object.assign(info, {result: 'unsupported'});
    }
    if (cookies.length && !resetting) {
      saveState(done);
      return Object.assign(info, {result: 'user-choice'});
    }
    // The cookie is written even when the page already has the right
    // language: it pins the language, so that a later change of the device
    // language (sent in Accept-Language) does not change YouTube's either.
    setPrefCookieHl(device.hl);
    done.hl = device.hl;
    saveState(done);
    if (current.toLowerCase() === device.hl.toLowerCase()) {
      return Object.assign(info, {result: 'ok'});
    }
    if (videoPlaying()) return Object.assign(info, {result: 'next-launch'});
    console.log(LOG, 'first launch: interface in "' + current +
        '", device in "' + device.tag + '": switching to "' + device.hl + '"');
    window.location.reload();
    return Object.assign(info, {result: 'reload'});
  }

  var waited = 0;
  function poll() {
    if (pickedOnThisPage) return;
    if (pageHl()) {
      try {
        last = decide();
      } catch (e) {
        last = {result: 'error', error: String(e)};
      }
      return;
    }
    waited += POLL_MS;
    if (waited >= MAX_WAIT_MS) {
      last = {result: 'no-page-language'};
      return;
    }
    setTimeout(poll, POLL_MS);
  }

  hookCookieWrites();

  window.__ttcAutoLanguage = {
    state: function() {
      return Object.assign({}, last, {stored: loadState()});
    },
    toYoutubeHl: toYoutubeHl,
  };
  setTimeout(poll, 0);
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_LANGUAGE_SCRIPT_H_
