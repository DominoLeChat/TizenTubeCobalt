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

#include "starboard/shared/starboard/player/filter/video_upscale_settings.h"

#include <atomic>

namespace starboard {

namespace {

// Always on: Clément asked for it to have no switch in the menus. It can
// still be turned off from the page with h5vcc.tizentube.SetVideoUpscale(),
// e.g. from the console when comparing.
std::atomic<bool> g_enabled{true};
// Picture cleanup: medium on Apple TV, off on Android TV (where it is new,
// to be turned on by the user) until the page script sets the user's level.
#if defined(__ANDROID__)
std::atomic<int> g_cleanup_level{0};
#else
std::atomic<int> g_cleanup_level{2};
#endif

// Tolerance above the screen height, so that e.g. 1080p x2 still counts for
// a 2160p screen with a few pixels less.
constexpr float kOvershootTolerance = 1.05f;

}  // namespace

void SetVideoUpscaleEnabled(bool enabled) {
  g_enabled.store(enabled, std::memory_order_relaxed);
}

bool IsVideoUpscaleEnabled() {
  return g_enabled.load(std::memory_order_relaxed);
}

void SetVideoCleanupLevel(int level) {
  g_cleanup_level.store(level < 0 ? 0 : level > 3 ? 3 : level,
                        std::memory_order_relaxed);
}

int GetVideoCleanupLevel() {
  return g_cleanup_level.load(std::memory_order_relaxed);
}

float ChooseVideoUpscaleFactor(int source_height,
                               int screen_height,
                               const std::vector<float>& supported) {
  if (source_height <= 0 || screen_height <= 0 ||
      source_height >= screen_height) {
    return 0;
  }
  const float limit = screen_height * kOvershootTolerance;
  float best = 0;
  for (float factor : supported) {
    if (factor > 1.f && source_height * factor <= limit && factor > best) {
      best = factor;
    }
  }
  return best;
}

}  // namespace starboard
