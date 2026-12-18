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
// From the remote inspector: window.__ttcAutoLanguage.state().
inline constexpr char kTizenTubeLanguageScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcAutoLanguage) return;
  var host = (window.location && window.location.hostname) || '';
  if (!/(^|\.)youtube\.com$/.test(host)) return;

  var STATE_KEY = 'tizentube.autolanguage';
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

  // hl values of the PREF cookies that hold nothing but "hl=xx": the format
  // the settings menu (and this script) writes. PREF cookies set by YouTube's
  // servers carry other fields too and are not a choice of the user.
  function plainPrefHls() {
    var found = [];
    var cookies = String(document.cookie || '').split(';');
    for (var i = 0; i < cookies.length; i++) {
      var c = cookies[i].replace(/^\s+/, '');
      if (c.indexOf('PREF=') !== 0) continue;
      var value = c.substring(5);
      if (value.indexOf('hl=') !== 0 || value.indexOf('&') >= 0) continue;
      var hl = value.substring(3);
      try {
        hl = decodeURIComponent(hl);
      } catch (e) {}
      if (hl) found.push(hl);
    }
    return found;
  }

  function setPrefCookieHl(hl) {
    // Same cookie as the I18N_LANGUAGE setting of the TizenTube userscript,
    // so that both keep overwriting a single cookie.
    var expires = new Date(Date.now());
    expires.setFullYear(expires.getFullYear() + 10);
    document.cookie = 'PREF=hl=' + hl + '; expires=' + expires.toUTCString() + ';';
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

  function decide() {
    var state = loadState();
    if (state.done) return {result: 'done-before', stored: state};
    var device = deviceLanguage();
    var current = pageHl();
    var cookies = plainPrefHls();
    var info = {device: device.tag, wanted: device.hl, page: current,
                cookie: cookies.join(',')};
    var done = {done: true, at: Date.now(), device: device.tag, page: current};
    if (!device.hl) {
      saveState(done);
      return Object.assign(info, {result: 'unsupported'});
    }
    if (cookies.length) {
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
