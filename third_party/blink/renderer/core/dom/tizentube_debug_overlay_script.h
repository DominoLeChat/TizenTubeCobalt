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
//  - audio: codec, format, PCM or Dolby passthrough, decoder, measured and
//    announced bitrate, audio effect settings, peak levels before and after
//    the effects (and whether the limiter works), their CPU cost, dropouts;
//  - CPU use of the app and of its busiest threads, core frequencies,
//    temperature, memory.
//
// Shown and hidden with "Surimpression de débogage" in the player's settings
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
  var formats = [];
  function rememberFormats(streamingData) {
    var list = streamingData.adaptiveFormats;
    var kept = [];
    for (var i = 0; i < list.length && kept.length < 80; i++) {
      var f = list[i];
      if (!f || typeof f.mimeType !== 'string') continue;
      kept.push({
        itag: f.itag,
        mime: f.mimeType,
        bitrate: f.averageBitrate || f.bitrate || 0,
        width: f.width || 0,
        height: f.height || 0,
        fps: f.fps || 0,
        quality: f.qualityLabel || '',
        drc: !!f.isDrc
      });
    }
    formats = kept;
  }

  function codecFamily(text) {
    var m = /(avc1|av01|vp09|vp9|vp8|hev1|hvc1|mp4a|opus|ec-3|ac-3|vorbis)/i
                .exec(text || '');
    if (!m) return '';
    var c = m[1].toLowerCase();
    return c === 'vp09' ? 'vp9' : c === 'hvc1' ? 'hev1' : c;
  }

  function findFormat(type, mime, height) {
    var family = codecFamily(mime);
    var best = null;
    for (var i = 0; i < formats.length; i++) {
      var f = formats[i];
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
        rememberFormats(result.streamingData);
      }
    } catch (e) {}
    return result;
  };

  // ---------------------------------------------------------------------
  // Formatting.
  function fixed(value, decimals) {
    return value.toFixed(decimals).replace('.', ',');
  }
  function rate(bitsPerSecond) {
    if (!(bitsPerSecond > 0)) return '—';
    if (bitsPerSecond >= 1e6) return fixed(bitsPerSecond / 1e6, 2) + ' Mb/s';
    return Math.round(bitsPerSecond / 1000) + ' kb/s';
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
           String(Math.abs(Math.round(value * 10) / 10)).replace('.', ',') +
           ' dB';
  }
  function hz(value) {
    return value >= 1000 ?
        String(Math.round(value / 100) / 10).replace('.', ',') + ' kHz' :
        Math.round(value) + ' Hz';
  }
  var EQ_LABELS = ['31', '62', '125', '250', '500', '1k', '2k', '4k', '8k',
                   '16k'];
  var BASS_MODES = ['naturelles', 'dynamiques', 'psychoacoustiques'];
  var CROSSFEED = ['', 'Meier', 'Chu Moy', 'bs2b'];

  // The native effect settings ("enabled=1 preamp=-1.0dB eq=[...]dB ...",
  // AudioEnhancerSettings::ToString()) in words, active effects only, in the
  // menu's terms: e.g. treble=-18dB is "aigus recréés +3", which adds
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
    if (preamp) on.push('préampli ' + signedDb(preamp));
    if (v.eq) {
      var bands = v.eq.replace(/[\[\]]|dB/g, '').split(',');
      var eq = [];
      for (var i = 0; i < bands.length; i++) {
        var gain = num(bands[i]);
        if (gain) {
          eq.push(EQ_LABELS[i] + (gain > 0 ? '+' : '-') + Math.abs(gain));
        }
      }
      if (eq.length) on.push('égaliseur ' + eq.join(' '));
    }
    m = /^mode(\d):([-+\d.]+)dB@([\d.]+)Hz/.exec(v.bass || '');
    if (m && num(m[2]) > 0) {
      on.push('basses ' + (BASS_MODES[+m[1]] || m[1]) + ' ' +
              signedDb(num(m[2])) + ' sous ' + hz(num(m[3])));
    }
    m = /^([-+\d.]+)dB@([\d.]+)Hz/.exec(v.clarity || '');
    if (m && num(m[1]) > 0) {
      on.push('clarté ' + signedDb(num(m[1])) + ' à ' + hz(num(m[2])));
    }
    m = /^([-+\d.]+)dB@([\d.]+)Hz/.exec(v.treble || '');
    if (m && num(m[1]) >= -40) {
      var level = Math.round((num(m[1]) + 27) / 3);
      on.push('aigus recréés ' + (level >= 1 && level <= 6 ?
                                      '+' + level :
                                      signedDb(num(m[1]))) +
              ' au-dessus de ' + hz(num(m[2])));
    }
    m = /^([-+\d.]+)dB:([\d.]+)/.exec(v.comp || '');
    if (m && num(m[2]) > 1) {
      on.push('compresseur ' + signedDb(num(m[1])) + ', ' +
              String(num(m[2])).replace('.', ',') + ':1');
    }
    m = /^([-+\d.]+)dB\(max\+([\d.]+)\)/.exec(v.agc || '');
    if (m && num(m[1]) >= -30) {
      on.push('normalisation ' + Math.round(num(m[1])) + ' dBFS (max +' +
              Math.round(num(m[2])) + ' dB)');
    }
    if (num(v.width) > 0) on.push('stéréo élargie ' + signedDb(num(v.width)));
    var crossfeed = Math.round(num(v.crossfeed));
    if (crossfeed > 0) on.push('crossfeed ' + (CROSSFEED[crossfeed] || crossfeed));
    var STRENGTH = ['', 'léger', 'moyen', 'fort'];
    var upscaler = Math.round(num(v.upscaler));
    if (upscaler > 0) on.push('upscaler IA ' + (STRENGTH[upscaler] || upscaler));
    var sonic = Math.round(num(v.sonic));
    if (sonic > 0) on.push('Sonic (BBE) ' + (STRENGTH[sonic] || sonic));
    var exciter = Math.round(num(v.exciter));
    if (exciter > 0) on.push('Exciter (Aphex) ' + (STRENGTH[exciter] || exciter));
    if (num(v.output)) on.push('sortie ' + signedDb(num(v.output)));
    return on;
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
      return ['  Synchro image/son : gérée par le matériel (tunnel)'];
    }
    if (!(nv.syncFrames > 0)) {
      return ['  Synchro image/son : ' +
              (video.paused ? 'en pause' : 'non mesurée')];
    }
    var average = nv.avOffsetMs;
    var worst = nv.avWorstMs;
    var sign = function(v) { return (v > 0 ? '+' : '') + fixed(v, 1); };
    var off = Math.max(Math.abs(average), Math.abs(worst) / 2);
    return ['  Synchro image/son ' + sign(average) + ' ms (pire ' +
            sign(worst) + ' ms' +
            (nv.avLateFrames ? ', ' + nv.avLateFrames + ' images en retard' :
                               '') + ')',
            off >= 40 ? BAD : off >= 16 || nv.avLateFrames > 0 ? WARN :
                              NORMAL];
  }

  function collect() {
    var now = Date.now();
    var n = nativeStats() || {};
    var lines = [];
    var cores = n.cpu && n.cpu.cores;
    lines.push(['TizenTube · débogage' + (n.abi ? ' · ' + n.abi : '') +
                (cores ? ' · ' + cores + ' cœurs' : ''), HEAD]);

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
      var vformat = vinfo && findFormat('video', vinfo.mime,
                                        video.videoHeight);
      var vcodec = vinfo ? codecOf(vinfo.mime) : nv.codec || '?';
      lines.push(['VIDÉO  ' + vcodec + ' ' +
                  video.videoWidth + '×' + video.videoHeight +
                  (fps ? ' · ' + Math.round(fps) + ' i/s' : '') +
                  (vformat ? ' · itag ' + vformat.itag +
                   (vformat.quality ? ' ' + vformat.quality : '') : ''),
                  HEAD]);
      if (nv.decoder) {
        lines.push(['  Décodeur ' + nv.decoder + ' (' +
                    (nv.hardware ? 'matériel' : 'LOGICIEL') +
                    (nv.ndk ? ', NDK' : '') + ')',
                    nv.hardware ? NORMAL : WARN]);
      }
      if (nv.outputMode) {
        lines.push(['  Sortie ' + nv.outputMode +
                    (nv.tunnel ? ' · mode tunnel' : '')]);
      }
      if (nv.upscale) {
        // "Upscale vidéo" (Apple TV): what it does, or why it doesn't.
        lines.push(['  Upscale ' + nv.upscale,
                    /→/.test(nv.upscale) ? OK : NORMAL]);
      }
      lines.push(syncLine(nv, video));
      lines.push(['  Débit ' + rate(mediaBitrate(vinfo)) +
                  (vformat && vformat.bitrate ?
                       ' (annoncé ' + rate(vformat.bitrate) + ')' : '') +
                  ' · réseau ' + rate(networkBitrate(vinfo, now) +
                                       networkBitrate(streams.audio, now))]);
      var percent = counts.total ? 100 * counts.dropped / counts.total : 0;
      lines.push(['  Images perdues ' + counts.dropped + ' / ' +
                  counts.total + ' (' + fixed(percent, 2) + ' %)' +
                  (droppedPerSecond > 0 ?
                       ' · +' + fixed(droppedPerSecond, 1) + '/s' : ''),
                  droppedPerSecond >= 1 ? BAD :
                  droppedPerSecond > 0 ? WARN : NORMAL]);
      var ahead = bufferAhead(video);
      lines.push(['  Tampon ' + fixed(ahead, 1) + ' s' +
                  (video.playbackRate !== 1 ?
                       ' · vitesse ' + video.playbackRate + '×' : '') +
                  (video.paused ? ' · en pause' : ''),
                  !video.paused && ahead < 2 ? WARN : NORMAL]);
      last = {video: video, time: now, total: counts.total,
              dropped: counts.dropped};
    } else {
      lines.push(['VIDÉO  aucune lecture en cours', HEAD]);
      last = null;
    }

    // Audio.
    var na = n.audio || {};
    var ainfo = streams.audio;
    var aformat = ainfo && findFormat('audio', ainfo.mime, 0);
    var passthrough = na.path === 'Passthrough';
    lines.push(['AUDIO  ' + (na.codec || codecOf(ainfo && ainfo.mime)) +
                (na.format ? ' · ' + na.format : '') +
                (na.path ? ' · ' + na.path : '') +
                (aformat ? ' · itag ' + aformat.itag : ''), HEAD]);
    if (ainfo || aformat) {
      lines.push(['  Débit ' + rate(mediaBitrate(ainfo)) +
                  (aformat && aformat.bitrate ?
                       ' (annoncé ' + rate(aformat.bitrate) + ')' : '')]);
    }
    if (na.decoder) lines.push(['  Décodeur ' + na.decoder]);
    if (passthrough) {
      lines.push(['  Effets : sans effet, flux Dolby envoyé tel quel à ' +
                  'l\'ampli/TV', WARN]);
    } else if (typeof na.effects === 'string' && na.effects) {
      var on = /enabled=1/.test(na.effects);
      var effects = describeEffects(na.effects);
      var head = '  Effets ' + (on ? 'ACTIFS' : 'désactivés') + ' : ';
      if (!effects.length) effects = ['aucun réglé'];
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
      lines.push(['  Crête entrée ' + db(na.peakInDb) + ' → sortie ' +
                  db(na.peakOutDb) + (limiterPct < 0 ? ' · limiteur actif' : ''),
                  limiterPct < 0 ? WARN : NORMAL]);
      if (limiterPct > 0) {
        lines.push(['  Limiteur ' + signedDb(na.limiterDb || 0) + ' au plus, ' +
                    (limiterPct < 1 ? '< 1' : fixed(limiterPct, 0)) +
                    ' % du temps', limiterPct >= 10 ? WARN : NORMAL]);
      }
      lines.push(['  Coût effets ' + fixed(na.dspLoad || 0, 2) +
                  ' % d\'un cœur (' + (na.dspUsPerBuffer || 0) +
                  ' µs/tampon)']);
    }
    if (typeof na.underflows === 'number') {
      lines.push(['  Coupures audio (sous-alimentation) : ' + na.underflows,
                  na.underflows > 0 ? WARN : NORMAL]);
    }

    // CPU and memory.
    var cpu = n.cpu || {};
    if (typeof cpu.process === 'number') {
      var freqs = (cpu.freqMhz || []).filter(function(f) { return f > 0; });
      lines.push(['CPU    appli ' + fixed(cpu.process, 0) + ' % (' +
                  fixed(cpu.processOfOneCore, 0) + ' % d\'un cœur)' +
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
      lines.push(['CPU    statistiques natives indisponibles', WARN]);
    }
    var mem = n.memory || {};
    if (mem.rssMb) {
      lines.push(['MÉM    appli ' + mem.rssMb + ' Mo' +
                  (mem.availableMb >= 0 && mem.totalMb ?
                       ' · libre ' + mem.availableMb + ' / ' + mem.totalMb +
                       ' Mo' : ''),
                  mem.availableMb >= 0 && mem.availableMb < 300 ? WARN : HEAD]);
    }
    var heap = window.performance && window.performance.memory;
    if (heap && heap.usedJSHeapSize) {
      lines.push(['  Tas JavaScript ' +
                  Math.round(heap.usedJSHeapSize / 1048576) + ' Mo']);
    }
    return lines;
  }

  function tick() {
    if (document.hidden) return;
    try {
      render(collect());
    } catch (e) {
      render([['TizenTube débogage : ' + e, BAD]]);
    }
  }

  function show() {
    if (timer) return;
    setNativeEnabled(true);
    nativeStats();  // Starts the CPU measurement window.
    last = null;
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
  // Player shortcut: a "Surimpression de débogage" item in the player's
  // settings panel (the popup with quality and speed), like YouTube's "Stats
  // for nerds". Picking it shows or hides the overlay and closes the panel.
  // Not stored: the overlay is off at each launch.
  var PLAYER_ITEM_ID = 'ttc-debug-player-item';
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
    var subtitle = {simpleText: timer ? 'Affichée' : 'Masquée'};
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
        title: {simpleText: 'Surimpression de débogage'},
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
    // Raw values, for logcat or the remote inspector.
    snapshot: function() {
      return {native: nativeStats(), video: streams.video,
              audio: streams.audio, formats: formats};
    }
  };
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_DEBUG_OVERLAY_SCRIPT_H_
