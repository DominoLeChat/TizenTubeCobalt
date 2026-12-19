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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_VIDEO_UPSCALER_H_
#define STARBOARD_TVOS_SHARED_MEDIA_VIDEO_UPSCALER_H_

#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>

#include <memory>

namespace starboard {

// Video upscale: upscales decoded frames to the screen resolution with
// VideoToolbox's low-latency super-resolution scaler (VTFrameProcessor with
// VTLowLatencySuperResolutionScalerConfiguration, tvOS 26+), a machine
// learning model made for real-time video, while enabled (always, by
// default; see
// starboard/shared/starboard/player/filter/video_upscale_settings.h).
//
// The scaler is looked up at run time, so the app still builds with older
// SDKs and still runs on older tvOS versions, without upscaling. Whatever
// goes wrong (no scaler, unsupported size or format, error, too slow for the
// frame rate), frames are shown as decoded; the debug overlay says why.
//
// Not thread-safe: use it from one thread at a time (the decoder's).
class VideoUpscaler {
 public:
  VideoUpscaler();
  ~VideoUpscaler();

  // |source| upscaled, with its attachments (color space, HDR metadata), as
  // a new +1 reference the caller releases. NULL when the frame should be
  // shown as it is.
  CVPixelBufferRef Upscale(CVPixelBufferRef source, CMTime presentation_time);

  // Whether Upscale() would upscale frames like |source| (same size and
  // format), so that a filter that runs before it can keep that format.
  // Sets the scaler up for them, like Upscale().
  bool WillUpscale(CVPixelBufferRef source);

 private:
  VideoUpscaler(const VideoUpscaler&) = delete;
  VideoUpscaler& operator=(const VideoUpscaler&) = delete;

  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_VIDEO_UPSCALER_H_
