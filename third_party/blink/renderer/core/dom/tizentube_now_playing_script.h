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

#ifndef THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_NOW_PLAYING_SCRIPT_H_
#define THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_NOW_PLAYING_SCRIPT_H_

namespace blink {

// Makes sure the system knows what is playing, like the official YouTube app:
// title, channel (as the artist), the video's picture, and the buttons
// "previous" / "next" / seek. The system shows it in its "Now Playing" screens
// (Apple TV Control Center, Android TV), and home automation reads it from
// there: Home Assistant's Apple TV integration (pyatv), or Android TV's media
// session.
//
// The app turns navigator.mediaSession into the system's now playing
// information (cobalt/browser/tvos/now_playing_tvos.mm on Apple TV,
// CobaltMediaSession.java on Android TV). This script fills
// navigator.mediaSession from YouTube's player when the page leaves it empty,
// with a title that belongs to another video, or without a picture:
//   - title, artist = channel name, from player.getVideoData();
//   - artwork = https://i.ytimg.com/vi/<id>/maxresdefault.jpg (1280x720) and
//     hqdefault.jpg (480x360, which every video has). The Apple TV side also
//     takes the video id from that address (Home Assistant's media_content_id);
//   - action handlers for previoustrack, nexttrack and seekto that use the
//     player, only when the page does not use the media session itself (then
//     it handles its actions too) and for actions it does not handle.
// Play and pause need no handler: the browser plays or pauses the video.
//
// From the remote inspector: window.__ttcNowPlaying.state().
inline constexpr char kTizenTubeNowPlayingScript[] = R"JS((function() {
  'use strict';
  if (window.__ttcNowPlaying) return;
  var host = (window.location && window.location.hostname) || '';
  if (!/(^|\.)youtube\.com$/.test(host)) return;
  var session = navigator.mediaSession;
  if (!session || typeof window.MediaMetadata !== 'function') return;

  var POLL_MS = 1000;
  var LOG = '[TizenTube now playing]';
  var last = {videoId: '', title: '', artist: '', updates: 0, error: ''};

  // Actions the page itself handles: leave them alone.
  var pageActions = {};
  var ourHandlers = {};
  var ours = null;
  var pageUsesSession = false;
  var originalSetActionHandler = session.setActionHandler;
  if (typeof originalSetActionHandler === 'function') {
    session.setActionHandler = function(action, handler) {
      if (handler !== ourHandlers[action]) {
        pageActions[action] = !!handler;
        if (!handler && ourHandlers[action]) {
          // The page drops its handler: ours takes over again below.
          delete ourHandlers[action];
        }
      }
      return originalSetActionHandler.apply(this, arguments);
    };
  }

  function player() {
    if (!document.querySelectorAll) return null;
    var found = document.querySelectorAll(
        '#movie_player, .html5-video-player, ytlr-player');
    for (var i = 0; i < found.length; i++) {
      if (typeof found[i].getVideoData === 'function') return found[i];
    }
    return null;
  }

  function videoElement() {
    var list = document.getElementsByTagName ?
        document.getElementsByTagName('video') : [];
    for (var i = 0; i < list.length; i++) {
      if (list[i].src || list[i].currentSrc) return list[i];
    }
    return list[0] || null;
  }

  function str(x) {
    return typeof x === 'string' ? x.trim() : '';
  }

  function artworkFor(id) {
    var base = 'https://i.ytimg.com/vi/' + id + '/';
    return [
      {src: base + 'maxresdefault.jpg', sizes: '1280x720', type: 'image/jpeg'},
      {src: base + 'hqdefault.jpg', sizes: '480x360', type: 'image/jpeg'},
    ];
  }

  function hasArtwork(metadata) {
    return !!(metadata && metadata.artwork && metadata.artwork.length);
  }

  function installHandlers(p) {
    if (typeof originalSetActionHandler !== 'function') return;
    var wanted = {
      previoustrack: function() {
        var q = player() || p;
        if (q && typeof q.previousVideo === 'function') q.previousVideo();
      },
      nexttrack: function() {
        var q = player() || p;
        if (q && typeof q.nextVideo === 'function') q.nextVideo();
      },
      seekto: function(details) {
        if (!details || typeof details.seekTime !== 'number') return;
        var q = player() || p;
        if (q && typeof q.seekTo === 'function') {
          q.seekTo(details.seekTime, true);
        } else {
          var v = videoElement();
          if (v) v.currentTime = details.seekTime;
        }
      },
    };
    Object.keys(wanted).forEach(function(action) {
      if (pageActions[action] || ourHandlers[action]) return;
      try {
        ourHandlers[action] = wanted[action];
        originalSetActionHandler.call(session, action, wanted[action]);
      } catch (e) {
        // Action not supported by this browser.
        delete ourHandlers[action];
      }
    });
  }

  function update() {
    try {
      var p = player();
      if (!p) return;
      var data = p.getVideoData() || {};
      var id = str(data.video_id);
      var title = str(data.title);
      if (!id || !title) return;
      var artist = str(data.author);

      var current = session.metadata;
      // Metadata we did not write: YouTube uses the media session itself,
      // and then handles its actions too (they may have been set before this
      // script ran, which it cannot see).
      if (current && current !== ours) pageUsesSession = true;
      if (!pageUsesSession) installHandlers(p);
      var currentTitle = current ? str(current.title) : '';
      var sameVideo = currentTitle === title;
      if (sameVideo && hasArtwork(current) && str(current.artist)) {
        // The page already says it all.
        last.videoId = id;
        return;
      }
      if (id === last.videoId && sameVideo && last.title === title &&
          last.artist === artist) {
        return;
      }
      ours = new window.MediaMetadata({
        title: title,
        artist: (sameVideo && str(current.artist)) || artist,
        album: (sameVideo && str(current.album)) || '',
        artwork: (sameVideo && hasArtwork(current)) ?
            current.artwork : artworkFor(id),
      });
      session.metadata = ours;
      last.videoId = id;
      last.title = title;
      last.artist = artist;
      last.updates++;
      console.log(LOG, 'metadata:', title, '/', artist, '(' + id + ')');
    } catch (e) {
      last.error = String(e && e.message || e);
    }
  }

  window.__ttcNowPlaying = {
    update: update,
    state: function() {
      var m = session.metadata;
      return {
        last: last,
        pageUsesSession: pageUsesSession,
        pageActions: pageActions,
        ourActions: Object.keys(ourHandlers),
        metadata: m ? {title: m.title, artist: m.artist, album: m.album,
                       artwork: (m.artwork || []).map(function(a) {
                         return a.src;
                       })} : null,
      };
    },
  };

  setInterval(update, POLL_MS);
  update();
})();)JS";

}  // namespace blink

#endif  // THIRD_PARTY_BLINK_RENDERER_CORE_DOM_TIZENTUBE_NOW_PLAYING_SCRIPT_H_
