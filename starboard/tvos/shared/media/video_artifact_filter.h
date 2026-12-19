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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_H_
#define STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_H_

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include <memory>

namespace starboard {

// "Nettoyage de l'image": removes what low-bitrate compression leaves in
// decoded frames (blocks, ringing and mosquito noise around edges, color
// blotches, banding in gradients) with Metal compute kernels (see
// video_artifact_filter_kernels.h), at the strength chosen in the settings
// (starboard/shared/starboard/player/filter/video_upscale_settings.h).
//
// 8-bit frames come out in 10 bits when |allow_ten_bit| (the display takes
// them as they are), so that the smoothed gradients don't band again; 8
// bits otherwise (the upscaler, which follows, wants the decoder's format).
//
// Whatever goes wrong (no GPU, unknown format, error, too slow for the frame
// rate), frames are shown as decoded; the debug overlay says why.
//
// Not thread-safe: use it from one thread at a time (the decoder's).
class VideoArtifactFilter {
 public:
  VideoArtifactFilter();
  ~VideoArtifactFilter();

  // |source| cleaned, with its attachments (color space, HDR metadata), as a
  // new +1 reference the caller releases. NULL when the frame should be
  // shown as it is.
  CVPixelBufferRef Process(CVPixelBufferRef source,
                           CMTime presentation_time,
                           bool allow_ten_bit);

 private:
  VideoArtifactFilter(const VideoArtifactFilter&) = delete;
  VideoArtifactFilter& operator=(const VideoArtifactFilter&) = delete;

  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_VIDEO_ARTIFACT_FILTER_H_
