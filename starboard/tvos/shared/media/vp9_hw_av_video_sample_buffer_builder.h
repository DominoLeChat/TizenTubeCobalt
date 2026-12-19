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

#ifndef STARBOARD_TVOS_SHARED_MEDIA_VP9_HW_AV_VIDEO_SAMPLE_BUFFER_BUILDER_H_
#define STARBOARD_TVOS_SHARED_MEDIA_VP9_HW_AV_VIDEO_SAMPLE_BUFFER_BUILDER_H_

#import <VideoToolbox/VideoToolbox.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <queue>

#include "starboard/common/ref_counted.h"
#include "starboard/shared/starboard/media/media_util.h"
#include "starboard/shared/starboard/player/job_thread.h"
#import "starboard/tvos/shared/media/av_video_sample_buffer_builder.h"
#import "starboard/tvos/shared/media/video_artifact_filter.h"
#import "starboard/tvos/shared/media/video_upscaler.h"

namespace starboard {

// Decodes VP9 (profile 0 and profile 2 / HDR10) with Apple's VideoToolbox
// decoder, made available to apps by
// VTRegisterSupplementalVideoDecoderIfAvailable() on tvOS 26.2+ (see
// playback_capabilities.mm). Google's own hardware builder is not open
// source, so this replaces it in TizenTube builds. Frames are decoded on a
// dedicated thread and handed to AVSampleBufferDisplayLayer already decoded,
// like Vp9SwAVVideoSampleBufferBuilder does.
class Vp9HwAVVideoSampleBufferBuilder : public AVVideoSampleBufferBuilder {
 public:
  explicit Vp9HwAVVideoSampleBufferBuilder(
      const VideoStreamInfo& video_stream_info);
  ~Vp9HwAVVideoSampleBufferBuilder() override;

  void Reset() override;
  void WriteInputBuffer(const scoped_refptr<InputBuffer>& input_buffer,
                        int64_t media_time_offset) override;
  void WriteEndOfStream() override;
  size_t GetPrerollFrameCount() const override;
  bool IsSampleAlreadyDecoded() const override { return true; }
  int64_t DecodingTimeNeededPerFrame() const override { return 0; }
  size_t GetMaxNumberOfCachedFrames() const override;

 private:
  // Only called on |decoder_thread_|.
  bool EnsureSession(const scoped_refptr<InputBuffer>& input_buffer);
  void TeardownSession();
  void DecodeOneBuffer();
  void DecodeEndOfStream();
  void OnFrameDecoded(const scoped_refptr<InputBuffer>& input_buffer,
                      OSStatus status,
                      VTDecodeInfoFlags info_flags,
                      CVImageBufferRef image_buffer);

  const bool is_hdr_;
  CFDictionaryRef pixel_buffer_attachments_ = nullptr;

  std::unique_ptr<JobThread> decoder_thread_;
  int64_t media_time_offset_ = 0;
  bool stream_ended_ = false;

  std::mutex pending_input_buffers_mutex_;
  // Guarded by |pending_input_buffers_mutex_|.
  std::queue<scoped_refptr<InputBuffer>> pending_input_buffers_;

  // Only used on |decoder_thread_|.
  VTDecompressionSessionRef session_ = nullptr;
  CMVideoFormatDescriptionRef format_description_ = nullptr;
  int session_width_ = 0;
  int session_height_ = 0;
  // "Upscale vidéo", made with the first decoded frame. Kept across seeks
  // (Reset()), so its model is loaded once per video. Only used on
  // |decoder_thread_|, and destroyed after it stopped.
  std::unique_ptr<VideoUpscaler> upscaler_;
  // "Nettoyage de l'image", made with the first decoded frame too.
  std::unique_ptr<VideoArtifactFilter> artifact_filter_;
  const size_t max_number_of_cached_frames_;
  const size_t preroll_frame_count_;
};

}  // namespace starboard

#endif  // STARBOARD_TVOS_SHARED_MEDIA_VP9_HW_AV_VIDEO_SAMPLE_BUFFER_BUILDER_H_
