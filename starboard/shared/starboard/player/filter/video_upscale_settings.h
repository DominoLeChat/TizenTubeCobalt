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

// Video upscale: upscale decoded video to the screen resolution with the
// platform's super-resolution scaler, where there is one.
//
// On by default and not in the menus. h5vcc.tizentube.SetVideoUpscale() can
// still switch it (debugging); platforms that can upscale read it for every
// decoded frame, so a change applies to the playing video right away.
//
// - tvOS 26+: VideoToolbox's low-latency super-resolution scaler (machine
//   learning, runs on the Neural Engine/GPU), see
//   starboard/tvos/shared/media/video_upscaler.h.
// - Android TV: decoded frames go straight from MediaCodec to the display
//   (punch-out), out of the app's reach. On NVIDIA SHIELD the system's own
//   "AI upscaling" applies there instead.
//
// Thread-safe.

#ifndef STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_VIDEO_UPSCALE_SETTINGS_H_
#define STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_VIDEO_UPSCALE_SETTINGS_H_

#include <vector>

namespace starboard {

void SetVideoUpscaleEnabled(bool enabled);
bool IsVideoUpscaleEnabled();

// "Nettoyage de l'image": strength of the compression artifact removal
// applied to decoded frames, 0 (off), 1 (léger), 2 (moyen, the default) or
// 3 (fort); other values are clamped. In the TizenTube settings menu
// (h5vcc.tizentube.SetVideoCleanup()), read for every decoded frame.
// tvOS only (starboard/tvos/shared/media/video_artifact_filter.h); on
// Android TV the frames never reach the app (see above).
void SetVideoCleanupLevel(int level);
int GetVideoCleanupLevel();

// The scale factor to use for a |source_height| pixel high video on a
// |screen_height| pixel high screen, among the |supported| factors: the
// largest one that does not go (much) past the screen, as anything above
// would be scaled down again by the display. 0 when upscaling would not help
// (the video is already at the screen's resolution, or every factor
// overshoots).
float ChooseVideoUpscaleFactor(int source_height,
                               int screen_height,
                               const std::vector<float>& supported);

}  // namespace starboard

#endif  // STARBOARD_SHARED_STARBOARD_PLAYER_FILTER_VIDEO_UPSCALE_SETTINGS_H_
