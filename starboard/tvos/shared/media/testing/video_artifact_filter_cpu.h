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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_TESTING_VIDEO_ARTIFACT_FILTER_CPU_H_
#define STARBOARD_TVOS_SHARED_MEDIA_TESTING_VIDEO_ARTIFACT_FILTER_CPU_H_

// Runs the Metal kernels of video_artifact_filter_kernels.h on the CPU.
//
// The kernel text is pulled out of the header first (it is a string there):
//
//   sed -n '/R"MSL(/,/)MSL"/p' \
//       starboard/tvos/shared/media/video_artifact_filter_kernels.h \
//       | sed '1d;$d' > /tmp/video_artifact_filter_kernels.inc
//
// and found with -I/tmp.

#include "starboard/tvos/shared/media/testing/metal_kernel_shim.h"
#include "starboard/tvos/shared/media/video_artifact_filter_params.h"

namespace metal_shim {
#define kernel
#define constant const
#include "video_artifact_filter_kernels.inc"
#undef kernel
#undef constant
}  // namespace metal_shim

namespace starboard {
namespace testing {

static_assert(sizeof(metal_shim::TTCArtifactParams) ==
                  sizeof(VideoArtifactParams),
              "same layout");

// One NV12/P010-like frame: unorm planes, Y (1 channel) and CbCr (2).
struct CpuFrame {
  metal_shim::Plane y;
  metal_shim::Plane uv;
};

inline metal_shim::TTCArtifactParams ToKernel(const VideoArtifactParams& p) {
  metal_shim::TTCArtifactParams k;
  k.to_code = p.to_code;
  k.out_step = p.out_step;
  k.out_unit = p.out_unit;
  k.out_max = p.out_max;
  k.sigma_space = p.sigma_space;
  k.sigma_range = p.sigma_range;
  k.deband_threshold = p.deband_threshold;
  k.deband_radius = p.deband_radius;
  k.deband_iterations = p.deband_iterations;
  k.sigma_guide = p.sigma_guide;
  k.radius = p.radius;
  k.padding2 = 0;
  return k;
}

// Filters |in| into |out| (whose planes must have the right sizes), the
// way video_artifact_filter.mm dispatches the four kernels.
inline void RunCpuFilter(CpuFrame& in, CpuFrame& out, int level,
                         VideoArtifactDepth in_depth,
                         VideoArtifactDepth out_depth) {
  using namespace metal_shim;
  const int height = in.y.height;
  const TTCArtifactParams luma = ToKernel(
      MakeVideoArtifactParams(level, height, false, in_depth, out_depth));
  const TTCArtifactParams chroma = ToKernel(
      MakeVideoArtifactParams(level, height, true, in_depth, out_depth));
  Plane smooth_y(in.y.width, in.y.height, 1);
  Plane smooth_uv(in.uv.width, in.uv.height, 2);
  Plane guide(in.uv.width, in.uv.height, 1);
  // The work textures are 16-bit floats on the device.
  smooth_y.half_float = true;
  smooth_uv.half_float = true;
  guide.half_float = true;
  for (int y = 0; y < in.uv.height; y++) {
    for (int x = 0; x < in.uv.width; x++) {
      ttc_guide(&in.y, &guide, chroma, uint2(uint(x), uint(y)));
    }
  }
  for (int y = 0; y < in.y.height; y++) {
    for (int x = 0; x < in.y.width; x++) {
      ttc_smooth_luma(&in.y, &smooth_y, luma, uint2(uint(x), uint(y)));
    }
  }
  for (int y = 0; y < in.uv.height; y++) {
    for (int x = 0; x < in.uv.width; x++) {
      ttc_smooth_chroma(&in.uv, &smooth_uv, &guide, chroma, uint2(uint(x), uint(y)));
    }
  }
  for (int y = 0; y < in.y.height; y++) {
    for (int x = 0; x < in.y.width; x++) {
      ttc_deband_luma(&smooth_y, &out.y, luma, uint2(uint(x), uint(y)));
    }
  }
  for (int y = 0; y < in.uv.height; y++) {
    for (int x = 0; x < in.uv.width; x++) {
      ttc_deband_chroma(&smooth_uv, &out.uv, chroma, uint2(uint(x), uint(y)));
    }
  }
}

}  // namespace testing
}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_TESTING_VIDEO_ARTIFACT_FILTER_CPU_H_
