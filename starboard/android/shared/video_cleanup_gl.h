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

// TizenTube "Picture cleanup" on Android TV. In punch-out mode MediaCodec
// normally decodes straight into the video SurfaceView, where nothing can
// touch the picture. With the cleanup on, it decodes into a SurfaceTexture
// instead; a thread of ours runs the OpenGL ES filters
// (video_cleanup_gl_shaders.h) and draws the result into the SurfaceView,
// each frame stamped with the render time MediaCodec was given
// (eglPresentationTimeANDROID), so frames are shown when they would have
// been without the cleanup and stay in sync with the sound.
//
// SDR only (the output is 8-bit RGB), without DRM or tunnel mode.

#ifndef STARBOARD_ANDROID_SHARED_VIDEO_CLEANUP_GL_H_
#define STARBOARD_ANDROID_SHARED_VIDEO_CLEANUP_GL_H_

#include <jni.h>

#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "starboard/android/shared/video_surface_texture_bridge.h"
#include "starboard/shared/starboard/player/filter/video_cleanup_speed.h"
#include "third_party/jni_zero/jni_zero.h"

namespace starboard {

class VideoCleanupGl final : public VideoSurfaceTextureBridge::Host {
 public:
  // Starts the filter, drawing into |output_surface| (the video
  // SurfaceView's Surface) frames of |width| x |height|. Null, with the
  // reason in |error|, when OpenGL ES 3 can't be set up.
  static std::unique_ptr<VideoCleanupGl> Create(
      JNIEnv* env,
      const jni_zero::JavaRef<jobject>& output_surface,
      int width,
      int height,
      std::string* error);

  // Stops the thread. Call after MediaCodec stopped writing into
  // input_surface(), and before |output_surface| is released.
  ~VideoCleanupGl();

  VideoCleanupGl(const VideoCleanupGl&) = delete;
  VideoCleanupGl& operator=(const VideoCleanupGl&) = delete;

  // The Surface to give MediaCodec as its output.
  const jni_zero::ScopedJavaGlobalRef<jobject>& input_surface() const {
    return input_surface_;
  }

  // The decoded frames' size changed (MediaCodec output format).
  void SetFrameSize(int width, int height);

  // The timestamp of each sample given to MediaCodec (decoder thread): the
  // video's real frame rate, whatever reaches the filter.
  void NoteInputTimestamp(int64_t timestamp_us);

  // VideoSurfaceTextureBridge::Host: a decoded frame is ready (any thread).
  void OnFrameAvailable() override;

 private:
  struct Gl;

  VideoCleanupGl(const jni_zero::JavaRef<jobject>& output_surface,
                 int width,
                 int height);

  void Run();
  bool Setup(JNIEnv* env, std::string* error);
  void Teardown(JNIEnv* env);
  // |frames|: frames the decoder gave since the last call (the texture
  // only keeps the latest).
  void DrawFrame(JNIEnv* env, int frames);
  void Report(const std::string& status);

  const VideoSurfaceTextureBridge bridge_;
  jni_zero::ScopedJavaGlobalRef<jobject> output_surface_;
  jni_zero::ScopedJavaGlobalRef<jobject> surface_texture_;
  jni_zero::ScopedJavaGlobalRef<jobject> input_surface_;

  std::atomic<int> width_;
  std::atomic<int> height_;
  // Smallest gap between consecutive input timestamps over the last window
  // (0 = not known yet). Written on the decoder thread.
  std::atomic<int64_t> frame_interval_us_{0};
  int64_t last_input_us_ = -1;
  int64_t window_min_us_ = 0;
  int window_count_ = 0;

  std::mutex mutex_;
  std::condition_variable condition_;
  bool setup_done_ = false;
  bool setup_ok_ = false;
  std::string setup_error_;
  bool stop_ = false;
  int pending_frames_ = 0;

  // Used by the GL thread only.
  std::unique_ptr<Gl> gl_;
  VideoCleanupSpeed speed_;
  std::string last_status_;
  bool swap_failed_ = false;
  bool gl_failed_ = false;
  bool update_failed_ = false;
  int traced_frames_ = 0;
  // Frames drawn, and frames given since the last measured one.
  int64_t draws_ = 0;
  int frames_since_timed_ = 0;
  // Frames MediaCodec gave and frames drawn, per second, for the overlay:
  // only the latest of several waiting frames is drawn.
  double rate_window_start_ms_ = 0;
  int received_in_window_ = 0;
  int drawn_in_window_ = 0;
  std::string rates_;

  std::thread thread_;
};

}  // namespace starboard

#endif  // STARBOARD_ANDROID_SHARED_VIDEO_CLEANUP_GL_H_
