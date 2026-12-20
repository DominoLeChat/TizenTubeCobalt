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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_DEBUG_OVERLAY_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_DEBUG_OVERLAY_SCRIPT_H_

namespace blink {

// TizenTube debug overlay: a box in the top right corner that shows, once a
// second, what the player is doing:
//  - video: codec, resolution, frame rate, itag, hardware or software
//    decoder, output mode, measured and announced bitrate, network
//    throughput, dropped frames, buffer;
//  - audio: codec, format, PCM or Dolby passthrough, decoder; the stream
//    really played (itag, from the player or its requests), its real bitrate
//    (compressed packets given to the decoder), the announced and file
//    bitrates, the audio streams YouTube offers for the video, what the codec
//    says (Opus mode and bandwidth, AAC profile), the measured bandwidth
//    before and after the effects, the audio output (HDMI, AirPlay,
//    Bluetooth...); audio effect settings, peak levels before and after the
//    effects (and whether the limiter works), their CPU cost, dropouts;
//  - CPU use of the app and of its busiest threads, core frequencies,
//    temperature, memory.
//
// Shown and hidden with "Debug overlay" in the player's settings
// panel (like YouTube's "Stats for nerds"); off at each launch. From the
// remote inspector: window.__ttcDebugOverlay.toggle() / .snapshot().
//
// Light: while it is hidden, it only counts the bytes the player appends to
// its SourceBuffers. Native values come from h5vcc.tizentube.GetDebugStats()
// (see
// starboard/shared/starboard/player/filter/tizentube_debug_stats.h).
//
// Runs in the main world: it only builds
// DOM nodes (no innerHTML), so YouTube's Trusted Types policy is not an issue.
inline constexpr char kTizenTubeDebugOverlayScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcDebugOverlay) return;

  var nativeParse = JSON.parse;
  var REFRESH_MS = 1000;

  // ---------------------------------------------------------------------
  // Formats offered by YouTube (itag, declared bitrate), from the player
  // responses, to name the streams being played.
  // The formats of the last player response, and those of the last few
  // videos (the app also asks for the next video's in advance).
  var formats = [];
  var formatSets = [];
  function rememberFormats(streamingData, videoId) {
    var list = streamingData.adaptiveFormats;
    var kept = [];
    for (var i = 0; i < list.length && kept.length < 80; i++) {
      var f = list[i];
      if (!f || typeof f.mimeType !== 'string') continue;
      var track = f.audioTrack || {};
      kept.push({
        itag: f.itag,
        mime: f.mimeType,
        bitrate: f.averageBitrate || f.bitrate || 0,
        peakBitrate: f.bitrate || 0,
        contentLength: +f.contentLength || 0,
        durationMs: +f.approxDurationMs || 0,
        width: f.width || 0,
        height: f.height || 0,
        fps: f.fps || 0,
        quality: f.qualityLabel || '',
        audioQuality: f.audioQuality || '',
        sampleRate: +f.audioSampleRate || 0,
        channels: f.audioChannels || 0,
        loudnessDb: typeof f.loudnessDb === 'number' ? f.loudnessDb : null,
        track: track.id || '',
        trackName: track.displayName || '',
        drc: !!f.isDrc || /drc/i.test(f.xtags || '')
      });
    }
    formats = kept;
    for (var j = 0; j < formatSets.length; j++) {
      if (formatSets[j].videoId === videoId) formatSets.splice(j--, 1);
    }
    formatSets.push({videoId: videoId || '', formats: kept});
    if (formatSets.length > 6) formatSets.shift();
  }

  // The set holding |itag| (with |contentLength| if known, which tells the
  // videos apart), newest first; else the last one.
  function formatSetFor(itag, contentLength) {
    for (var pass = 0; pass < 2; pass++) {
      for (var i = formatSets.length - 1; i >= 0; i--) {
        var list = formatSets[i].formats;
        for (var j = 0; j < list.length; j++) {
          if (String(list[j].itag) !== String(itag)) continue;
          if (pass === 0 && contentLength &&
              list[j].contentLength !== contentLength) {
            continue;
          }
          return {list: list, format: list[j]};
        }
      }
    }
    return {list: formats, format: null};
  }

  // ---------------------------------------------------------------------
  // The streams really played: from the player ("stats for nerds" API), else
  // from its media requests (googlevideo.com/videoplayback?itag=...&clen=
  // ...&dur=...). With SABR (one request for all streams, the itag inside
  // the body), only the player can tell.
  var requested = {audio: null, video: null};
  var sabrSeen = 0;
  function onMediaRequest(url) {
    if (typeof url !== 'string' || url.indexOf('videoplayback') < 0) return;
    var query = url.split('?')[1] || '';
    var params = {};
    var pairs = query.split('&');
    for (var i = 0; i < pairs.length; i++) {
      var eq = pairs[i].indexOf('=');
      if (eq <= 0) continue;
      try {
        params[pairs[i].slice(0, eq)] =
            decodeURIComponent(pairs[i].slice(eq + 1).replace(/\+/g, ' '));
      } catch (e) {}
    }
    if (params.sabr === '1' || /\/sabr\//.test(url)) sabrSeen = Date.now();
    if (!params.itag) return;
    var type = /^audio\//.test(params.mime || '') ? 'audio' :
               /^video\//.test(params.mime || '') ? 'video' : null;
    if (!type) {
      var known = formatSetFor(params.itag, +params.clen || 0).format;
      type = known ? known.mime.split('/')[0] : null;
    }
    if (type !== 'audio' && type !== 'video') return;
    requested[type] = {
      itag: params.itag,
      contentLength: +params.clen || 0,
      duration: +params.dur || 0,
      mime: params.mime || '',
      xtags: params.xtags || '',
      time: Date.now()
    };
  }

  function hookRequests() {
    var XHR = window.XMLHttpRequest;
    if (XHR && XHR.prototype && XHR.prototype.open) {
      var open = XHR.prototype.open;
      XHR.prototype.open = function(method, url) {
        try {
          onMediaRequest(String(url));
        } catch (e) {}
        return open.apply(this, arguments);
      };
    }
    if (typeof window.fetch === 'function') {
      var fetch = window.fetch;
      window.fetch = function(input) {
        try {
          onMediaRequest(typeof input === 'string' ? input :
                         input && input.url ? String(input.url) :
                         String(input));
        } catch (e) {}
        return fetch.apply(this, arguments);
      };
    }
  }
  hookRequests();

  // The player's own report, as in its "stats for nerds": e.g. codecs
  // "vp09.00.51.08 (308) / opus (251)", or afmt "251".
  var playerElement = null;
  function playerReport() {
    var candidates = [];
    if (playerElement && playerElement.isConnected !== false) {
      candidates.push(playerElement);
    }
    var found = document.querySelectorAll ?
        document.querySelectorAll(
            '#movie_player, .html5-video-player, ytlr-player') : [];
    for (var i = 0; i < found.length; i++) candidates.push(found[i]);
    for (var j = 0; j < candidates.length; j++) {
      var player = candidates[j];
      var report = {};
      try {
        if (typeof player.getStatsForNerds === 'function') {
          var nerds = player.getStatsForNerds() || {};
          var m = /\((\d+)\)\s*\/\s*[^(]*\((\d+)\)/.exec(nerds.codecs || '');
          if (m) {
            report.videoItag = m[1];
            report.audioItag = m[2];
          }
        }
        if (!report.audioItag && typeof player.getVideoStats === 'function') {
          var stats = player.getVideoStats() || {};
          if (stats.afmt) report.audioItag = String(stats.afmt);
          if (stats.fmt) report.videoItag = String(stats.fmt);
        }
      } catch (e) {}
      if (report.audioItag) {
        playerElement = player;
        return report;
      }
    }
    return {};
  }

  // The id of the video being played, from the player.
  function playedVideoId() {
    var candidates = [];
    if (playerElement && playerElement.isConnected !== false) {
      candidates.push(playerElement);
    }
    var found = document.querySelectorAll ?
        document.querySelectorAll(
            '#movie_player, .html5-video-player, ytlr-player') : [];
    for (var i = 0; i < found.length; i++) candidates.push(found[i]);
    for (var j = 0; j < candidates.length; j++) {
      try {
        if (typeof candidates[j].getVideoData === 'function') {
          var data = candidates[j].getVideoData() || {};
          if (data.video_id) return String(data.video_id);
        }
      } catch (e) {}
    }
    return '';
  }

  // The formats of the video being played. The app also asks for the next
  // video's formats in advance, so the last player response may be another
  // video's: go by the played video's id, else by the played video itag.
  function playedVideoFormats() {
    var id = playedVideoId();
    if (id) {
      for (var i = formatSets.length - 1; i >= 0; i--) {
        if (formatSets[i].videoId === id) return formatSets[i].formats;
      }
    }
    var report = playerReport();
    var request = requested.video;
    var recent = request && Date.now() - request.time < 120000;
    var itag = report.videoItag || (recent ? request.itag : '');
    if (itag) {
      var set = formatSetFor(itag, recent && request.itag === itag ?
                                       request.contentLength : 0);
      if (set.format) return set.list;
    }
    return formats;
  }

  // The audio stream played: its itag, where we know it from, and its format.
  function playedAudio(ainfo, nativeCodec) {
    var report = playerReport();
    var request = requested.audio;
    var recent = request && Date.now() - request.time < 120000;
    var itag = report.audioItag || (recent ? request.itag : '');
    var source = report.audioItag ? 'player' : itag ? 'requests' : '';
    var set = itag ? formatSetFor(itag, recent && request.itag === itag ?
                                            request.contentLength : 0) :
                     {list: playedVideoFormats(), format: null};
    var format = set.format;
    if (!format) {
      format = findFormat('audio', ainfo ? ainfo.mime : nativeCodec || '', 0,
                          set.list);
      source = format ? 'guessed (same codec)' : source;
    }
    return {
      itag: itag || (format ? String(format.itag) : ''),
      source: source,
      format: format,
      list: set.list,
      request: recent && (!itag || request.itag === itag) ? request : null,
      sabr: Date.now() - sabrSeen < 120000
    };
  }

  function codecFamily(text) {
    var m = /(avc1|av01|vp09|vp9|vp8|hev1|hvc1|mp4a|opus|ec-3|ac-3|vorbis)/i
                .exec(text || '');
    if (!m) return '';
    var c = m[1].toLowerCase();
    return c === 'vp09' ? 'vp9' : c === 'hvc1' ? 'hev1' : c;
  }

  function findFormat(type, mime, height, list) {
    list = list || formats;
    var family = codecFamily(mime);
    var best = null;
    for (var i = 0; i < list.length; i++) {
      var f = list[i];
      if (f.mime.indexOf(type + '/') !== 0) continue;
      if (family && codecFamily(f.mime) !== family) continue;
      if (type === 'video' && height && f.height !== height) continue;
      if (!best || (type === 'audio' && !f.drc && best.drc)) best = f;
    }
    return best;
  }

  // ---------------------------------------------------------------------
  // Media Source accounting: the stream bitrates as they are really
  // downloaded. Bytes appended / seconds of media they added = media bitrate;
  // bytes appended / wall time = network throughput.
  var streams = {video: null, audio: null};
  var infoKey = typeof Symbol === 'function' ? Symbol('ttcDebug') :
                '__ttcDebugInfo';

  function bufferedSeconds(sourceBuffer) {
    try {
      var ranges = sourceBuffer.buffered;
      var total = 0;
      for (var i = 0; i < ranges.length; i++) {
        total += ranges.end(i) - ranges.start(i);
      }
      return total;
    } catch (e) {
      return -1;
    }
  }

  function onUpdateEnd(info, sourceBuffer) {
    var total = bufferedSeconds(sourceBuffer);
    if (total < 0) return;
    var added = total - info.bufferedTotal;
    info.bufferedTotal = total;
    if (info.pendingBytes > 0 && added > 0.05 && added < 60) {
      info.samples.push([info.pendingBytes, added]);
      if (info.samples.length > 12) info.samples.shift();
    }
    info.pendingBytes = 0;
  }

  function hookMediaSource() {
    var MS = window.MediaSource;
    var SB = window.SourceBuffer;
    if (!MS || !SB || !MS.prototype.addSourceBuffer ||
        !SB.prototype.appendBuffer) {
      return;
    }
    var addSourceBuffer = MS.prototype.addSourceBuffer;
    MS.prototype.addSourceBuffer = function(mime) {
      var sourceBuffer = addSourceBuffer.apply(this, arguments);
      try {
        var type = /^\s*audio\//i.test(mime) ? 'audio' :
                   /^\s*video\//i.test(mime) ? 'video' : null;
        if (type && sourceBuffer) {
          var info = {
            type: type,
            mime: String(mime),
            pendingBytes: 0,
            bufferedTotal: 0,
            samples: [],
            network: []
          };
          sourceBuffer[infoKey] = info;
          streams[type] = info;
          sourceBuffer.addEventListener('updateend', function() {
            onUpdateEnd(info, sourceBuffer);
          });
        }
      } catch (e) {}
      return sourceBuffer;
    };
    var appendBuffer = SB.prototype.appendBuffer;
    SB.prototype.appendBuffer = function(data) {
      var info = this[infoKey];
      if (info && data) {
        var bytes = data.byteLength || 0;
        info.pendingBytes += bytes;
        info.network.push([Date.now(), bytes]);
        if (info.network.length > 200) info.network.shift();
      }
      return appendBuffer.apply(this, arguments);
    };
  }
  hookMediaSource();

  function mediaBitrate(info) {
    if (!info || info.samples.length === 0) return 0;
    var bytes = 0;
    var seconds = 0;
    for (var i = 0; i < info.samples.length; i++) {
      bytes += info.samples[i][0];
      seconds += info.samples[i][1];
    }
    return seconds > 0 ? bytes * 8 / seconds : 0;
  }

  // Throughput over the last 10 seconds of downloads.
  function networkBitrate(info, now) {
    if (!info) return 0;
    var bytes = 0;
    for (var i = 0; i < info.network.length; i++) {
      if (now - info.network[i][0] <= 10000) bytes += info.network[i][1];
    }
    return bytes * 8 / 10;
  }

  var previousParse = JSON.parse;
  JSON.parse = function() {
    var result = previousParse.apply(this, arguments);
    try {
      if (result && result.streamingData &&
          Array.isArray(result.streamingData.adaptiveFormats)) {
        rememberFormats(result.streamingData,
                        result.videoDetails && result.videoDetails.videoId);
      }
    } catch (e) {}
    return result;
  };

  // ---------------------------------------------------------------------
  // Formatting.
  function fixed(value, decimals) {
    return value.toFixed(decimals);
  }
  // With a no-break space, so that wrap() keeps the unit with its number.
  function rate(bitsPerSecond) {
    if (!(bitsPerSecond > 0)) return '—';
    if (bitsPerSecond >= 1e6) {
      return fixed(bitsPerSecond / 1e6, 2) + '\u00a0Mb/s';
    }
    return Math.round(bitsPerSecond / 1000) + '\u00a0kb/s';
  }
  function db(value) {
    if (typeof value !== 'number') return '—';
    if (value <= -119) return 'silence';
    return (value > 0 ? '+' : '') + fixed(value, 1) + ' dBFS';
  }
  // Longest line, in characters: longer ones are wrapped by the overlay itself
  // (the TV's layout does not always wrap the box's text at its edge).
  var MAX_CHARS = 60;
  function wrap(text) {
    if (text.length <= MAX_CHARS) return [text];
    var indent = /^ */.exec(text)[0] + '  ';
    var words = text.trim().split(' ');
    var out = [];
    var line = /^ */.exec(text)[0];
    var lineHasWord = false;
    for (var i = 0; i < words.length; i++) {
      var word = words[i];
      if (lineHasWord && line.length + 1 + word.length > MAX_CHARS) {
        out.push(line);
        // Do not start a line with a separator.
        if (word === '·') continue;
        line = indent;
        lineHasWord = false;
      }
      line += (lineHasWord ? ' ' : '') + word;
      lineHasWord = true;
    }
    out.push(line);
    return out;
  }

  function signedDb(value) {
    return (value > 0 ? '+' : value < 0 ? '-' : '') +
           String(Math.abs(Math.round(value * 10) / 10)) +
           ' dB';
  }
  function hz(value) {
    return value >= 1000 ?
        String(Math.round(value / 100) / 10) + ' kHz' :
        Math.round(value) + ' Hz';
  }
  var EQ_LABELS = ['31', '62', '125', '250', '500', '1k', '2k', '4k', '8k',
                   '16k'];
  var BASS_MODES = ['natural', 'dynamic', 'psychoacoustic'];
  var CROSSFEED = ['', 'Meier', 'Chu Moy', 'bs2b'];

  // The native effect settings ("enabled=1 preamp=-1.0dB eq=[...]dB ...",
  // AudioEnhancerSettings::ToString()) in words, active effects only, in the
  // menu's terms: e.g. treble=-18dB is "treble restoration +3", which adds
  // regenerated treble 18 dB under the source band; agc=-100dB is "off".
  function describeEffects(text) {
    var v = {};
    var re = /(\w+)=(\[[^\]]*\]|\S+)/g;
    var m;
    while ((m = re.exec(text))) v[m[1]] = m[2];
    function num(value) {
      var n = parseFloat(value);
      return isNaN(n) ? 0 : n;
    }
    var on = [];
    var preamp = num(v.preamp);
    if (preamp) on.push('preamp ' + signedDb(preamp));
    if (v.eq) {
      var bands = v.eq.replace(/[\[\]]|dB/g, '').split(',');
      var eq = [];
      for (var i = 0; i < bands.length; i++) {
        var gain = num(bands[i]);
        if (gain) {
          eq.push(EQ_LABELS[i] + (gain > 0 ? '+' : '-') + Math.abs(gain));
        }
      }
      if (eq.length) on.push('equalizer ' + eq.join(' '));
    }
    m = /^mode(\d):([-+\d.]+)dB@([\d.]+)Hz/.exec(v.bass || '');
    if (m && num(m[2]) > 0) {
      on.push('bass ' + (BASS_MODES[+m[1]] || m[1]) + ' ' +
              signedDb(num(m[2])) + ' below ' + hz(num(m[3])));
    }
    m = /^([-+\d.]+)dB@([\d.]+)Hz/.exec(v.clarity || '');
    if (m && num(m[1]) > 0) {
      on.push('clarity ' + signedDb(num(m[1])) + ' at ' + hz(num(m[2])));
    }
    m = /^([-+\d.]+)dB@([\d.]+)Hz/.exec(v.treble || '');
    if (m && num(m[1]) >= -40) {
      var level = Math.round((num(m[1]) + 27) / 3);
      on.push('treble restoration ' + (level >= 1 && level <= 6 ?
                                      '+' + level :
                                      signedDb(num(m[1]))) +
              ' above ' + hz(num(m[2])));
    }
    m = /^([-+\d.]+)dB:([\d.]+)/.exec(v.comp || '');
    if (m && num(m[2]) > 1) {
      on.push('compressor ' + signedDb(num(m[1])) + ', ' +
              String(num(m[2])) + ':1');
    }
    m = /^([-+\d.]+)dB\(max\+([\d.]+)\)/.exec(v.agc || '');
    if (m && num(m[1]) >= -30) {
      on.push('normalization ' + Math.round(num(m[1])) + ' dBFS (max +' +
              Math.round(num(m[2])) + ' dB)');
    }
    if (num(v.width) > 0) on.push('stereo width ' + signedDb(num(v.width)));
    var crossfeed = Math.round(num(v.crossfeed));
    if (crossfeed > 0) on.push('crossfeed ' + (CROSSFEED[crossfeed] || crossfeed));
    var STRENGTH = ['', 'light', 'medium', 'strong'];
    var upscaler = Math.round(num(v.upscaler));
    if (upscaler > 0) on.push('AI upscaler ' + (STRENGTH[upscaler] || upscaler));
    var sonic = Math.round(num(v.sonic));
    if (sonic > 0) on.push('Sonic (BBE) ' + (STRENGTH[sonic] || sonic));
    var exciter = Math.round(num(v.exciter));
    if (exciter > 0) on.push('Exciter (Aphex) ' + (STRENGTH[exciter] || exciter));
    if (num(v.output)) on.push('output ' + signedDb(num(v.output)));
    return on;
  }

  var AUDIO_QUALITY = {
    AUDIO_QUALITY_ULTRALOW: 'ultra low',
    AUDIO_QUALITY_LOW: 'low',
    AUDIO_QUALITY_MEDIUM: 'medium',
    AUDIO_QUALITY_HIGH: 'high'
  };

  function audioCodecName(mime) {
    var family = codecFamily(mime);
    if (family === 'mp4a') {
      // mp4a.40.5 / .29: HE-AAC (SBR), the low bitrate AAC.
      return /mp4a\.40\.(5|29)\b/.test(mime) ? 'he-aac' : 'aac';
    }
    return family || codecOf(mime);
  }

  function shortRate(bitsPerSecond) {
    return Math.round(bitsPerSecond / 1000) + 'k';
  }

  // The audio streams offered for the video (in the played one's language,
  // if several), best first, the played one marked.
  function offeredAudio(list, played) {
    var track = played && played.track;
    var audio = [];
    for (var i = 0; i < list.length; i++) {
      var f = list[i];
      if (f.mime.indexOf('audio/') !== 0) continue;
      if (track && f.track && f.track !== track) continue;
      audio.push(f);
    }
    audio.sort(function(a, b) { return b.bitrate - a.bitrate; });
    return audio;
  }

  // The video streams offered, best first (definition, then bitrate), one
  // per definition and codec.
  function videoCodecName(mime) {
    var codec = codecOf(mime);
    return /^(vp9|vp09)/.test(codec) ? 'vp9' : /^avc1/.test(codec) ? 'avc' :
           /^av01/.test(codec) ? 'av1' : codec.split('.')[0];
  }
  function offeredVideo(list) {
    var video = [];
    var seen = {};
    var sorted = list.filter(function(f) {
      return f.mime.indexOf('video/') === 0;
    }).sort(function(a, b) {
      return (b.height - a.height) || (b.bitrate - a.bitrate);
    });
    for (var i = 0; i < sorted.length; i++) {
      var key = sorted[i].height + videoCodecName(sorted[i].mime);
      if (seen[key]) continue;
      seen[key] = true;
      video.push(sorted[i]);
    }
    return video;
  }

  function codecOf(mime) {
    var m = /codecs="?([^";]+)/.exec(mime || '');
    return m ? m[1] : (mime || '?');
  }

  // ---------------------------------------------------------------------
  // The overlay.
  var WARN = '#ffcc4d';
  var BAD = '#ff6b6b';
  var OK = '#7ee787';
  var NORMAL = '#e8e8e8';
  var HEAD = '#8ab4f8';

  var box = null;
  var lineNodes = [];
  var timer = 0;
  var last = null;  // Previous sample, for per-second deltas.

  function createBox() {
    box = document.createElement('div');
    box.id = 'ttc-debug-overlay';
    var s = box.style;
    s.position = 'fixed';
    s.top = '2.5%';
    s.right = '1.5%';
    s.zIndex = '2147483647';
    s.maxWidth = '46%';
    s.padding = '10px 14px';
    s.borderRadius = '8px';
    s.background = 'rgba(0, 0, 0, 0.74)';
    s.color = NORMAL;
    s.font = '15px/1.38 "Roboto Mono", "Droid Sans Mono", monospace';
    s.whiteSpace = 'pre-wrap';
    s.pointerEvents = 'none';
    (document.body || document.documentElement).appendChild(box);
  }

  function render(input) {
    if (!box || !box.parentNode) createBox();
    var lines = [];
    for (var k = 0; k < input.length; k++) {
      var parts = wrap(input[k][0]);
      for (var p = 0; p < parts.length; p++) {
        lines.push([parts[p], input[k][1]]);
      }
    }
    for (var i = 0; i < lines.length; i++) {
      var node = lineNodes[i];
      if (!node) {
        node = lineNodes[i] = document.createElement('div');
        box.appendChild(node);
      }
      if (node.textContent !== lines[i][0]) node.textContent = lines[i][0];
      var color = lines[i][1] || NORMAL;
      if (node.style.color !== color) node.style.color = color;
      if (node.style.display) node.style.display = '';
    }
    for (var j = lines.length; j < lineNodes.length; j++) {
      lineNodes[j].style.display = 'none';
    }
  }

  function nativeStats() {
    var bridge = window.h5vcc && window.h5vcc.tizentube;
    if (!bridge || typeof bridge.GetDebugStats !== 'function') return null;
    try {
      return nativeParse(bridge.GetDebugStats());
    } catch (e) {
      return null;
    }
  }

  function setNativeEnabled(enabled) {
    var bridge = window.h5vcc && window.h5vcc.tizentube;
    if (bridge && typeof bridge.SetDebugStatsEnabled === 'function') {
      try {
        bridge.SetDebugStatsEnabled(enabled);
      } catch (e) {}
    }
  }

  function bufferAhead(video) {
    try {
      var t = video.currentTime;
      for (var i = 0; i < video.buffered.length; i++) {
        if (video.buffered.start(i) <= t + 0.1 && video.buffered.end(i) >= t) {
          return video.buffered.end(i) - t;
        }
      }
    } catch (e) {}
    return 0;
  }

  function frameCounts(video) {
    try {
      if (typeof video.getVideoPlaybackQuality === 'function') {
        var q = video.getVideoPlaybackQuality();
        return {dropped: q.droppedVideoFrames || 0,
                total: q.totalVideoFrames || 0};
      }
    } catch (e) {}
    return {dropped: video.webkitDroppedFrameCount || 0,
            total: video.webkitDecodedFrameCount || 0};
  }

  // Picture vs sound: how far the frames shown lag (+) or lead (-) the
  // audio clock, before the TV's own processing.
  function syncLine(nv, video) {
    if (nv.tunnel) {
      return ['  A/V sync: handled by the hardware (tunnel)'];
    }
    if (!(nv.syncFrames > 0) && nv.leadFrames > 0) {
      // Apple TV: one clock for picture and sound; a frame is on time if it
      // reaches the display before its timestamp.
      if (nv.leadLateFrames > 0) {
        return ['  A/V sync: ' + nv.leadLateFrames +
                ' frames reached the display too late (worst ' +
                fixed(-nv.leadMinMs, 1) + ' ms)', BAD];
      }
      return ['  A/V sync OK: one clock for picture and sound, frames ready ' +
              fixed(nv.leadMinMs, 0) + ' ms ahead or more', OK];
    }
    if (!(nv.syncFrames > 0)) {
      return ['  A/V sync: ' +
              (video.paused ? 'paused' : 'not measured')];
    }
    var average = nv.avOffsetMs;
    var worst = nv.avWorstMs;
    var sign = function(v) { return (v > 0 ? '+' : '') + fixed(v, 1); };
    var off = Math.max(Math.abs(average), Math.abs(worst) / 2);
    return ['  A/V sync ' + sign(average) + ' ms (worst ' +
            sign(worst) + ' ms' +
            (nv.avLateFrames ? ', ' + nv.avLateFrames + ' late frames' :
                               '') + ')',
            off >= 40 ? BAD : off >= 16 || nv.avLateFrames > 0 ? WARN :
                              NORMAL];
  }

  // What audio is really played, and how good it is.
  var bandwidthHistory = [];
  function audioStreamLines(lines, na, ainfo, played, bandwidthIn) {
    var aformat = played.format;
    if (aformat) {
      var what = [];
      what.push('Stream itag ' + aformat.itag + ' ' +
                audioCodecName(aformat.mime));
      if (aformat.sampleRate) what.push(hz(aformat.sampleRate));
      if (aformat.channels) {
        what.push(aformat.channels === 1 ? 'mono' :
                  aformat.channels === 2 ? 'stereo' :
                  aformat.channels + ' channels');
      }
      if (aformat.audioQuality) {
        what.push('quality ' + (AUDIO_QUALITY[aformat.audioQuality] ||
                                aformat.audioQuality.toLowerCase()));
      }
      if (aformat.drc) what.push('stable volume (DRC)');
      if (aformat.trackName) what.push(aformat.trackName);
      lines.push(['  ' + what.join(' · ') +
                  (played.source ? ' [' + played.source + ']' : ''),
                  /guessed/.test(played.source) ? WARN : NORMAL]);
    } else if (played.sabr) {
      lines.push(['  Stream: unknown (YouTube on SABR, player silent)', WARN]);
    }

    // Bitrates: real (compressed packets decoded), announced, file average,
    // and the old Media Source estimate.
    var real = typeof na.encodedKbps === 'number' ? na.encodedKbps * 1000 : 0;
    var parts = [];
    if (real) {
      parts.push('Real bitrate ' + rate(real) +
                 (typeof na.encodedAvgKbps === 'number' &&
                          na.encodedSeconds >= 5 ?
                      ' (avg ' + rate(na.encodedAvgKbps * 1000) + ' over ' +
                          na.encodedSeconds + ' s)' : ''));
    } else {
      parts.push('Bitrate ' + rate(mediaBitrate(ainfo)));
    }
    if (aformat && aformat.bitrate) parts.push('announced ' + rate(aformat.bitrate));
    var request = played.request;
    var fileRate = request && request.contentLength && request.duration ?
        request.contentLength * 8 / request.duration :
        aformat && aformat.contentLength && aformat.durationMs ?
        aformat.contentLength * 8000 / aformat.durationMs : 0;
    if (fileRate) parts.push('file ' + rate(fileRate));
    if (ainfo || aformat || real) {
      var shown = real || (aformat && aformat.bitrate) || 0;
      lines.push(['  ' + parts.join(' · '),
                  shown && shown < 96000 ? WARN : NORMAL]);
    }

    // What YouTube offers: is the best one played?
    var offered = offeredAudio(played.list || [], aformat);
    if (offered.length) {
      var items = [];
      for (var i = 0; i < offered.length && items.length < 6; i++) {
        var f = offered[i];
        var mine = aformat && String(f.itag) === String(aformat.itag) &&
                   f.drc === aformat.drc;
        items.push((mine ? '▶' : '') + f.itag + ' ' + audioCodecName(f.mime) +
                   ' ' + shortRate(f.bitrate) + (f.drc ? ' drc' : ''));
      }
      var best = offered[0];
      var notBest = aformat && best.bitrate > aformat.bitrate * 1.2;
      lines.push(['  Offered ' + items.join(' · '),
                  notBest ? WARN : NORMAL]);
      if (notBest) {
        lines.push(['  YouTube is not playing its best stream (itag ' +
                    best.itag + ', ' + rate(best.bitrate) + ')', WARN]);
      }
    }

    if (na.codecDetail) {
      lines.push(['  Codec ' + na.codecDetail,
                  /HE-AAC|band (4|6|8|12) kHz/.test(na.codecDetail) ? WARN :
                                                                      NORMAL]);
    }
    // The highest of the last 5 measurements: quiet passages have little
    // treble, the codec's cut shows on the loud ones.
    if (bandwidthIn) {
      bandwidthHistory.push([bandwidthIn.inHz || -1, bandwidthIn.outHz || -1]);
      if (bandwidthHistory.length > 5) bandwidthHistory.shift();
    }
    var bandwidth = {inHz: -1, outHz: -1};
    for (var h = 0; h < bandwidthHistory.length; h++) {
      bandwidth.inHz = Math.max(bandwidth.inHz, bandwidthHistory[h][0]);
      bandwidth.outHz = Math.max(bandwidth.outHz, bandwidthHistory[h][1]);
    }
    if (bandwidth.inHz > 0 || bandwidth.outHz > 0) {
      var khz = function(value) {
        return value > 0 ? fixed(value / 1000, 1) + ' kHz' : '—';
      };
      lines.push(['  Bandwidth ' + khz(bandwidth.inHz) +
                  (bandwidth.outHz > 0 ?
                       ' → after effects ' + khz(bandwidth.outHz) : ''),
                  bandwidth.inHz > 0 && bandwidth.inHz < 15000 ? WARN :
                                                                  NORMAL]);
    }
    if (na.output) {
      lines.push(['  Output ' + na.output,
                  /Bluetooth/.test(na.output) ? WARN : NORMAL]);
    }
    if (na.latencyMs > 0) {
      // The AI upscaler delays the sound; the player plays it (or moves its
      // clock) earlier by as much, so it stays on the picture.
      lines.push(['  Effects delay ' + fixed(na.latencyMs, 0) +
                  ' ms, compensated (sound kept in sync with the picture)',
                  OK]);
    }
  }

  function collect() {
    var now = Date.now();
    var n = nativeStats() || {};
    var lines = [];
    var cores = n.cpu && n.cpu.cores;
    lines.push(['TizenTube · debug' + (n.abi ? ' · ' + n.abi : '') +
                (cores ? ' · ' + cores + ' cores' : ''), HEAD]);

    // Video.
    var video = document.querySelector('video');
    var nv = n.video || {};
    var vinfo = streams.video;
    if (video && video.videoWidth) {
      var counts = frameCounts(video);
      var fps = 0;
      var droppedPerSecond = 0;
      if (last && last.video === video && now > last.time) {
        var dt = (now - last.time) / 1000;
        fps = Math.max(0, counts.total - last.total) / dt;
        droppedPerSecond = Math.max(0, counts.dropped - last.dropped) / dt;
      }
      var vformats = playedVideoFormats();
      var vformat = vinfo && findFormat('video', vinfo.mime,
                                        video.videoHeight, vformats);
      var vcodec = vinfo ? codecOf(vinfo.mime) : nv.codec || '?';
      lines.push(['VIDEO  ' + vcodec + ' ' +
                  video.videoWidth + '×' + video.videoHeight +
                  (fps ? ' · ' + Math.round(fps) + ' fps' : '') +
                  (vformat ? ' · itag ' + vformat.itag +
                   (vformat.quality ? ' ' + vformat.quality : '') : ''),
                  HEAD]);
      if (nv.decoder) {
        lines.push(['  Decoder ' + nv.decoder + ' (' +
                    (nv.hardware ? 'hardware' : 'SOFTWARE') +
                    (nv.ndk ? ', NDK' : '') + ')',
                    nv.hardware ? NORMAL : WARN]);
      }
      if (nv.outputMode) {
        lines.push(['  Output ' + nv.outputMode +
                    (nv.tunnel ? ' · tunnel mode' : '')]);
      }
      var offeredV = offeredVideo(vformats);
      if (offeredV.length > 1) {
        var vitems = [];
        for (var k = 0; k < offeredV.length && vitems.length < 5; k++) {
          var o = offeredV[k];
          var played = vformat && String(o.itag) === String(vformat.itag);
          vitems.push((played ? '▶' : '') + o.itag + ' ' +
                      videoCodecName(o.mime) + ' ' +
                      (o.quality || o.height + 'p') + ' ' +
                      shortRate(o.bitrate));
        }
        // A higher definition in a codec this device decodes (VP9, H.264)
        // that isn't played.
        var better = null;
        for (var b = 0; b < offeredV.length && !better; b++) {
          if (/^(vp9|avc)$/.test(videoCodecName(offeredV[b].mime)) &&
              offeredV[b].height > video.videoHeight) {
            better = offeredV[b];
          }
        }
        lines.push(['  Offered ' + vitems.join(' · '),
                    better ? WARN : NORMAL]);
        if (better) {
          lines.push(['  YouTube is not playing the best resolution (itag ' +
                      better.itag + ', ' + (better.quality ||
                      better.height + 'p') + ')', WARN]);
        }
      }
      if (nv.cleanup) {
        // "Picture cleanup" (Apple TV): level, size, cost, or why not.
        lines.push(['  Cleanup ' + nv.cleanup,
                    /bits/.test(nv.cleanup) && !/lowered/.test(nv.cleanup) ?
                        OK :
                    /slow|lowered|error|failed|closed|not enough/.test(nv.cleanup) ?
                        WARN : NORMAL]);
      }
      if (nv.upscale) {
        // "Video upscale" (Apple TV): what it does, or why it doesn't.
        lines.push(['  Upscale ' + nv.upscale,
                    /→/.test(nv.upscale) ? OK : NORMAL]);
      }
      lines.push(syncLine(nv, video));
      lines.push(['  Bitrate ' + rate(mediaBitrate(vinfo)) +
                  (vformat && vformat.bitrate ?
                       ' (announced ' + rate(vformat.bitrate) + ')' : '') +
                  ' · network ' + rate(networkBitrate(vinfo, now) +
                                       networkBitrate(streams.audio, now))]);
      var percent = counts.total ? 100 * counts.dropped / counts.total : 0;
      lines.push(['  Dropped frames ' + counts.dropped + ' / ' +
                  counts.total + ' (' + fixed(percent, 2) + '%)' +
                  (droppedPerSecond > 0 ?
                       ' · +' + fixed(droppedPerSecond, 1) + '/s' : ''),
                  droppedPerSecond >= 1 ? BAD :
                  droppedPerSecond > 0 ? WARN : NORMAL]);
      var ahead = bufferAhead(video);
      lines.push(['  Buffer ' + fixed(ahead, 1) + ' s' +
                  (video.playbackRate !== 1 ?
                       ' · speed ' + video.playbackRate + '×' : '') +
                  (video.paused ? ' · paused' : ''),
                  !video.paused && ahead < 2 ? WARN : NORMAL]);
      last = {video: video, time: now, total: counts.total,
              dropped: counts.dropped};
    } else {
      lines.push(['VIDEO  nothing playing', HEAD]);
      last = null;
    }

    // Audio.
    var na = n.audio || {};
    var ainfo = streams.audio;
    var played = playedAudio(ainfo, na.codec);
    var aformat = played.format;
    var passthrough = na.path === 'Passthrough';
    lines.push(['AUDIO  ' + (na.codec || codecOf(ainfo && ainfo.mime)) +
                (na.format ? ' · ' + na.format : '') +
                (na.path ? ' · ' + na.path : '') +
                (played.itag ? ' · itag ' + played.itag : ''), HEAD]);
    audioStreamLines(lines, na, ainfo, played, n.bandwidth);
    if (na.decoder) lines.push(['  Decoder ' + na.decoder]);
    if (passthrough) {
      lines.push(['  Effects: none, Dolby stream sent as is to the ' +
                  'receiver/TV', WARN]);
    } else if (typeof na.effects === 'string' && na.effects) {
      var on = /enabled=1/.test(na.effects);
      var effects = describeEffects(na.effects);
      var head = '  Effects ' + (on ? 'ON' : 'off') + ': ';
      if (!effects.length) effects = ['none set'];
      // Whole effects per line, so that none is cut in two.
      var text = head + effects[0];
      for (var e = 1; e < effects.length; e++) {
        if (text.length + 3 + effects[e].length > MAX_CHARS) {
          lines.push([text, on ? OK : NORMAL]);
          text = '    ' + effects[e];
        } else {
          text += ' · ' + effects[e];
        }
      }
      lines.push([text, on ? OK : NORMAL]);
    }
    if (na.effectDetail) lines.push(['  ' + na.effectDetail]);
    if (!passthrough && typeof na.peakInDb === 'number') {
      // The limiter's own report (gain reduction, share of the time); older
      // builds only gave the output peak, at the -1 dBFS ceiling.
      var limiterPct = typeof na.limiterPct === 'number' ? na.limiterPct :
          /enabled=1/.test(na.effects || '') && na.peakOutDb >= -1.3 ? -1 : 0;
      lines.push(['  Peak in ' + db(na.peakInDb) + ' → out ' +
                  db(na.peakOutDb) + (limiterPct < 0 ? ' · limiter active' : ''),
                  limiterPct < 0 ? WARN : NORMAL]);
      if (limiterPct > 0) {
        lines.push(['  Limiter ' + signedDb(na.limiterDb || 0) + ' at most, ' +
                    (limiterPct < 1 ? '< 1' : fixed(limiterPct, 0)) +
                    '% of the time', limiterPct >= 10 ? WARN : NORMAL]);
      }
      lines.push(['  Effects cost ' + fixed(na.dspLoad || 0, 2) +
                  '% of a core (' + (na.dspUsPerBuffer || 0) +
                  ' µs/buffer)']);
    }
    if (typeof na.underflows === 'number') {
      lines.push(['  Audio dropouts (underflows): ' + na.underflows,
                  na.underflows > 0 ? WARN : NORMAL]);
    }

    // CPU and memory.
    var cpu = n.cpu || {};
    if (typeof cpu.process === 'number') {
      var freqs = (cpu.freqMhz || []).filter(function(f) { return f > 0; });
      lines.push(['CPU    app ' + fixed(cpu.process, 0) + '% (' +
                  fixed(cpu.processOfOneCore, 0) + '% of a core)' +
                  (freqs.length ? ' · ' + freqs.join('/') + ' MHz' : '') +
                  (cpu.tempC ? ' · ' + fixed(cpu.tempC, 0) + ' °C' : ''),
                  cpu.process >= 85 || cpu.tempC >= 80 ? BAD :
                  cpu.process >= 60 || cpu.tempC >= 70 ? WARN : HEAD]);
      if (cpu.threads && cpu.threads.length) {
        lines.push(['  ' + cpu.threads.map(function(t) {
          return t.name + ' ' + fixed(t.pct, 0) + '%';
        }).join(' · ') + ' (' + cpu.threadCount + ' threads)']);
      }
    } else if (!n.cpu) {
      lines.push(['CPU    native statistics unavailable', WARN]);
    }
    var mem = n.memory || {};
    if (mem.rssMb) {
      lines.push(['MEM    app ' + mem.rssMb + ' MB' +
                  (mem.availableMb >= 0 && mem.totalMb ?
                       ' · free ' + mem.availableMb + ' / ' + mem.totalMb +
                       ' MB' : ''),
                  mem.availableMb >= 0 && mem.availableMb < 300 ? WARN : HEAD]);
    }
    var heap = window.performance && window.performance.memory;
    if (heap && heap.usedJSHeapSize) {
      lines.push(['  JavaScript heap ' +
                  Math.round(heap.usedJSHeapSize / 1048576) + ' MB']);
    }
    return lines;
  }

  function tick() {
    if (document.hidden) return;
    try {
      render(collect());
    } catch (e) {
      render([['TizenTube debug: ' + e, BAD]]);
    }
  }

  function show() {
    if (timer) return;
    setNativeEnabled(true);
    nativeStats();  // Starts the CPU measurement window.
    last = null;
    bandwidthHistory = [];
    tick();
    timer = setInterval(tick, REFRESH_MS);
  }

  function hide() {
    if (timer) clearInterval(timer);
    timer = 0;
    setNativeEnabled(false);
    if (box && box.parentNode) box.parentNode.removeChild(box);
    box = null;
    lineNodes = [];
  }

  // ---------------------------------------------------------------------
  // Player shortcut: a "Debug overlay" item in the player's
  // settings panel (the popup with quality and speed), like YouTube's "Stats
  // for nerds". Picking it shows or hides the overlay and closes the panel.
  // Not stored: the overlay is off at each launch.
  var PLAYER_ITEM_ID = 'ttc-debug-player-item';

  // The overlay itself is in English; the player menu item follows YouTube's
  // interface language (English, or French when YouTube is in French).
  function isFrench() {
    try {
      var hl = (window.yt && window.yt.config_ && window.yt.config_.HL) ||
               (document.documentElement && document.documentElement.lang) ||
               (window.navigator && window.navigator.language) || '';
      return /^fr\b/i.test(String(hl));
    } catch (e) {
      return false;
    }
  }
  var TOGGLE_COMMAND = 'ttcDebugOverlayToggle';

  function addPlayerItem(command) {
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
    var french = isFrench();
    var subtitle = {simpleText: timer ? (french ? 'Affichée' : 'Shown') :
                                        (french ? 'Masquée' : 'Hidden')};
    for (var i = 0; i < list.items.length; i++) {
      // The app may reuse the same popup command: refresh, don't duplicate.
      if (list.items[i] && list.items[i].ttcDebugItem === PLAYER_ITEM_ID) {
        list.items[i].compactLinkRenderer.subtitle = subtitle;
        return;
      }
    }
    var endpoint = {};
    endpoint[TOGGLE_COMMAND] = true;
    list.items.push({
      ttcDebugItem: PLAYER_ITEM_ID,
      compactLinkRenderer: {
        title: {simpleText: french ? 'Surimpression de débogage' :
                                     'Debug overlay'},
        subtitle: subtitle,
        icon: {iconType: 'INFO'},
        serviceEndpoint: endpoint
      }
    });
  }

  // Hooks the TV app's resolveCommand(), like the audio settings script and
  // the userscript do. Whatever the order of the hooks, the item is added
  // once (by id) and the toggle command, which only this hook knows, is
  // passed on by the others until it gets here. The flags of the hook below
  // are copied, so that the audio hook, which wants to stay outermost,
  // doesn't wrap again because of this one.
  function hookResolveCommand() {
    var apps = window._yttv;
    if (!apps) return;
    for (var name in apps) {
      var app = apps[name];
      var instance = app && app.instance;
      if (!instance || typeof instance.resolveCommand !== 'function') continue;
      if (instance.resolveCommand.ttcDebugHooked) return;
      var original = instance.resolveCommand;
      var hooked = function(command, options) {
        try {
          if (command && command[TOGGLE_COMMAND]) {
            window.__ttcDebugOverlay.toggle();
            original.call(this, {signalAction: {signal: 'POPUP_BACK'}},
                          options);
            return true;
          }
          addPlayerItem(command);
        } catch (e) {
          console.warn('[TizenTube debug] menu hook:', e);
        }
        return original.apply(this, arguments);
      };
      for (var flag in original) {
        if (/^ttc.*Hooked$/.test(flag)) hooked[flag] = original[flag];
      }
      hooked.ttcDebugHooked = true;
      instance.resolveCommand = hooked;
      return;
    }
  }
  setInterval(hookResolveCommand, 500);

  window.__ttcDebugOverlay = {
    show: show,
    hide: hide,
    toggle: function() {
      if (timer) hide(); else show();
    },
    // Formatting, for tests.
    describeEffects: describeEffects,
    wrap: wrap,
    collect: collect,
    // Raw values, for logcat or the remote inspector.
    snapshot: function() {
      return {native: nativeStats(), video: streams.video,
              audio: streams.audio, formats: formats,
              requested: requested, player: playerReport()};
    }
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_DEBUG_OVERLAY_SCRIPT_H_
