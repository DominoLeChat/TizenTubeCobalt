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

#ifndef COBALT_BROWSER_TVOS_NOW_PLAYING_TVOS_H_
#define COBALT_BROWSER_TVOS_NOW_PLAYING_TVOS_H_

#include <memory>

namespace content {
class WebContents;
}  // namespace content

namespace cobalt {

// Publishes what the page plays (navigator.mediaSession: title, channel,
// artwork, play/pause, position) to tvOS "Now Playing"
// (MPNowPlayingInfoCenter), and routes the system's remote commands
// (MPRemoteCommandCenter: play, pause, next, previous, seek) back to the page.
//
// This is what the Control Center, the Remote app on iPhone and home
// automation (Home Assistant's Apple TV integration, through pyatv) read.
// Upstream Cobalt left the tvOS media session disabled (b/377019873), so the
// app reported nothing at all.
class NowPlayingTvos {
 public:
  virtual ~NowPlayingTvos() = default;

  // Observes the media session of `web_contents`, which must outlive the
  // returned object.
  static std::unique_ptr<NowPlayingTvos> Create(
      content::WebContents* web_contents);
};

}  // namespace cobalt

#endif  // COBALT_BROWSER_TVOS_NOW_PLAYING_TVOS_H_
