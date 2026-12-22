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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_PARAMS_H_
#define STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_PARAMS_H_

#include <algorithm>

namespace starboard {

// Same layout as TTCArtifactParams in video_artifact_filter_kernels.h.
struct VideoArtifactParams {
  float to_code;
  float out_step;
  float out_unit;
  float out_max;
  // Weight of the outer ring of the smoothing (radius 2) next to the inner
  // one.
  float outer_weight;
  float sigma_range;
  float deband_threshold;
  float deband_radius;
  float sigma_guide;
  // Deband directions (2 reads each), 0 = deband off.
  int deband_iterations;
  // Smoothing rings: 0 = no smoothing, 1 = the 3x3 neighbourhood (4
  // filtered reads), 2 = also out to 5x5 (4 more).
  int radius;
  // Weight of the pixel itself in the smoothing (the blocks weigh 1).
  float center_weight;
};
static_assert(sizeof(VideoArtifactParams) == 48, "matches the Metal struct");

// Pixel depth of a plane, as Metal reads it.
enum class VideoArtifactDepth {
  // 8-bit unorm (NV12 '420v'/'420f').
  kEightBit,
  // 10 bits in the top of 16-bit unorm (P010 'x420'/'xf20').
  kTenBitIn16,
};

// The parameters of one plane for strength |level| (1 Light, 2 Medium,
// 3 Strong). |video_height| is the luma height: distances grow with the
// picture so that the result looks the same at any resolution.
inline VideoArtifactParams MakeVideoArtifactParams(int level,
                                                   int video_height,
                                                   bool chroma,
                                                   VideoArtifactDepth in,
                                                   VideoArtifactDepth out) {
  // Per level, in 8-bit code values and 1080p luma pixels. Tuned on VP9
  // encodes at YouTube's lowest 1080p bitrates (~400 kb/s): the luma range
  // stays under the contrast of fine detail; chroma, which carries little
  // detail and the worst blotches, gets more.
  //                                 off   Light Medium Strong
  static constexpr float kLumaRange[] = {0.f, 1.5f, 2.5f, 3.5f};
  static constexpr float kChromaRange[] = {0.f, 3.f, 6.f, 10.f};
  static constexpr float kGuide[] = {0.f, 2.f, 2.5f, 3.f};
  static constexpr float kLumaThreshold[] = {0.f, 1.5f, 2.f, 3.f};
  static constexpr float kChromaThreshold[] = {0.f, 1.5f, 2.5f, 3.5f};
  static constexpr float kRadius[] = {0.f, 12.f, 16.f, 20.f};
  // Cost: texture reads are almost all of it. Each smoothing ring is 4
  // bilinear reads (each the mean of 2 or 4 pixels, for the price of one),
  // each deband direction 2. Reads per luma pixel, center included:
  //                          Light Medium Strong
  //   up to 1080p:             7     9      15
  //   above 1080p:             3     7       9
  // (v2.6.6 read 17/21/41 at any size, exp() per read, plus a work
  // texture written and read again.)
  // Above 1080p there are 2 to 4 times more pixels, and each artifact
  // covers more of them, so a small window does less: Light only debands.
  static constexpr int kLumaRings[] = {0, 1, 1, 2};
  static constexpr int kLumaRingsLarge[] = {0, 0, 1, 1};
  static constexpr int kIterations[] = {0, 1, 2, 3};
  static constexpr int kIterationsLarge[] = {0, 1, 1, 2};
  static constexpr int kChromaIterations[] = {0, 1, 1, 2};
  level = std::clamp(level, 0, 3);
  const bool large = video_height > 1200;
  const float scale = std::clamp(video_height / 1080.f, 0.25f, 2.f);

  VideoArtifactParams p = {};
  p.to_code = in == VideoArtifactDepth::kEightBit ? 255.f * 4.f
                                                   : 65535.f / 64.f;
  if (out == VideoArtifactDepth::kEightBit) {
    p.out_step = 4.f;
    p.out_unit = 1.f / 255.f;
    p.out_max = 255.f;
  } else {
    p.out_step = 1.f;
    p.out_unit = 64.f / 65535.f;
    p.out_max = 1023.f;
  }
  // Chroma is at half resolution.
  const float plane_scale = chroma ? scale / 2.f : scale;
  p.outer_weight = 0.5f;
  p.center_weight = 1.f;
  p.sigma_range = (chroma ? kChromaRange : kLumaRange)[level] * 4.f;
  p.sigma_guide = chroma ? kGuide[level] * 4.f : 0.f;
  p.deband_threshold =
      (chroma ? kChromaThreshold : kLumaThreshold)[level] * 4.f;
  p.deband_radius = std::max(2.f, kRadius[level] * plane_scale);
  if (chroma) {
    // A quarter of the pixels: one ring covers 6x6 luma pixels. The pixel
    // itself counts less than on luma (it is already in each 2x2 block):
    // chroma carries little detail and the worst blotches.
    // Above 1080p, Light leaves chroma to the deband, like luma.
    p.radius = level == 0 || (large && level == 1) ? 0 : 1;
    p.center_weight = 0.25f;
    p.deband_iterations = kChromaIterations[level];
  } else {
    p.radius = (large ? kLumaRingsLarge : kLumaRings)[level];
    p.deband_iterations = (large ? kIterationsLarge : kIterations)[level];
  }
  return p;
}

}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_PARAMS_H_
