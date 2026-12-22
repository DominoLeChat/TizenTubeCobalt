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

#include "starboard/android/shared/video_cleanup_gl.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

#include "starboard/android/shared/video_cleanup_gl_shaders.h"
#include "starboard/common/log.h"
#include "starboard/configuration_constants.h"
#include "starboard/shared/starboard/player/filter/tizentube_debug_stats.h"
#include "starboard/shared/starboard/player/filter/video_upscale_settings.h"
#include "starboard/system.h"
#include "starboard/tvos/shared/media/video_artifact_filter_params.h"

namespace starboard {
namespace {

#ifndef EGL_OPENGL_ES3_BIT_KHR
#define EGL_OPENGL_ES3_BIT_KHR 0x00000040
#endif

using PresentationTimeFunction = EGLBoolean (*)(EGLDisplay,
                                                EGLSurface,
                                                EGLnsecsANDROID);

std::string Size(int width, int height) {
  return std::to_string(width) + "×" + std::to_string(height);
}

// Crash guard. A file marks "the filter is drawing"; it is removed when the
// video ends normally. Found at the next start, it means the app closed
// while the filter ran (likely a GPU driver crash): the cleanup then stays
// off until the app is started again, so one crash doesn't become a loop.
std::string CrashMarkerPath() {
  std::vector<char> path(kSbFileMaxPath);
  if (!SbSystemGetPath(kSbSystemPathCacheDirectory, path.data(),
                       path.size())) {
    return std::string();
  }
  return std::string(path.data()) + "/tizentube_cleanup_running";
}

// |stage| is what the cleanup is doing (shown after a crash, to tell where
// it happened); nullptr removes the marker.
void SetCrashMarker(const char* stage) {
  const std::string path = CrashMarkerPath();
  if (path.empty()) {
    return;
  }
  if (!stage) {
    unlink(path.c_str());
    return;
  }
  const int fd = open(path.c_str(), O_CREAT | O_WRONLY | O_TRUNC, 0600);
  if (fd >= 0) {
    const ssize_t written = write(fd, stage, strlen(stage));
    (void)written;
    close(fd);
  }
}

// The stage the app closed in last time, or empty. Read once per app run.
const std::string& CrashedLastTime() {
  static const std::string stage = [] {
    const std::string path = CrashMarkerPath();
    if (path.empty() || access(path.c_str(), F_OK) != 0) {
      return std::string();
    }
    char text[128] = {};
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd >= 0) {
      const ssize_t length = read(fd, text, sizeof(text) - 1);
      (void)length;
      close(fd);
    }
    unlink(path.c_str());
    return std::string(text[0] ? text : "unknown");
  }();
  return stage;
}

double NowMs() {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

GLuint CompileShader(GLenum type,
                     std::initializer_list<const char*> parts,
                     std::string* error) {
  std::string text;
  for (const char* part : parts) {
    text += part;
  }
  GLuint shader = glCreateShader(type);
  const char* source = text.c_str();
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint compiled = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
  if (!compiled) {
    char log[512] = {};
    glGetShaderInfoLog(shader, sizeof(log) - 1, nullptr, log);
    *error = std::string("shader error: ") + log;
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}

GLuint LinkProgram(GLuint vertex, GLuint fragment, std::string* error) {
  if (!vertex || !fragment) {
    return 0;
  }
  GLuint program = glCreateProgram();
  glAttachShader(program, vertex);
  glAttachShader(program, fragment);
  glLinkProgram(program);
  glDeleteShader(fragment);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  if (!linked) {
    char log[512] = {};
    glGetProgramInfoLog(program, sizeof(log) - 1, nullptr, log);
    *error = std::string("shader link error: ") + log;
    glDeleteProgram(program);
    return 0;
  }
  return program;
}

}  // namespace

struct VideoCleanupGl::Gl {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLContext context = EGL_NO_CONTEXT;
  EGLSurface surface = EGL_NO_SURFACE;
  ANativeWindow* window = nullptr;
  PresentationTimeFunction presentation_time = nullptr;

  GLuint source_texture = 0;
  GLuint copy = 0;
  GLuint fused = 0;

  // Size of the window's buffers.
  int window_width = 0;
  int window_height = 0;

};

// static
std::unique_ptr<VideoCleanupGl> VideoCleanupGl::Create(
    JNIEnv* env,
    const jni_zero::JavaRef<jobject>& output_surface,
    int width,
    int height,
    std::string* error) {
  SB_DCHECK(error);
  if (width <= 0 || height <= 0) {
    *error = "unknown video size";
    return nullptr;
  }
  if (!CrashedLastTime().empty()) {
    *error = "off: the app closed while it was running last time, at \"" +
             CrashedLastTime() + "\" (restart the app to try again)";
    return nullptr;
  }
  SetCrashMarker("setup");
  std::unique_ptr<VideoCleanupGl> cleanup(
      new VideoCleanupGl(output_surface, width, height));
  cleanup->thread_ = std::thread(&VideoCleanupGl::Run, cleanup.get());
  std::unique_lock lock(cleanup->mutex_);
  cleanup->condition_.wait(lock, [&] { return cleanup->setup_done_; });
  if (!cleanup->setup_ok_) {
    *error = cleanup->setup_error_;
    lock.unlock();
    return nullptr;  // The destructor joins the thread.
  }
  lock.unlock();
  return cleanup;
}

VideoCleanupGl::VideoCleanupGl(const jni_zero::JavaRef<jobject>& output_surface,
                               int width,
                               int height)
    : bridge_(this),
      output_surface_(output_surface),
      width_(width),
      height_(height),
      gl_(new Gl) {}

VideoCleanupGl::~VideoCleanupGl() {
  {
    std::lock_guard lock(mutex_);
    stop_ = true;
  }
  condition_.notify_all();
  if (thread_.joinable()) {
    thread_.join();
  }
}

void VideoCleanupGl::SetFrameSize(int width, int height) {
  if (width > 0 && height > 0) {
    width_.store(width);
    height_.store(height);
  }
}

void VideoCleanupGl::NoteInputTimestamp(int64_t timestamp_us) {
  // Samples are in decoding order: the smallest positive gap over a window
  // is the frame interval, even with reordered frames. Seeks and gaps of
  // 200 ms or more are ignored.
  constexpr int kWindow = 64;
  if (last_input_us_ >= 0) {
    const int64_t gap = timestamp_us - last_input_us_;
    if (gap > 0 && gap < 200000 &&
        (window_min_us_ == 0 || gap < window_min_us_)) {
      window_min_us_ = gap;
    }
  }
  last_input_us_ = timestamp_us;
  if (++window_count_ >= kWindow) {
    if (window_min_us_ > 0) {
      frame_interval_us_.store(window_min_us_);
    }
    window_count_ = 0;
    window_min_us_ = 0;
  }
}

void VideoCleanupGl::OnFrameAvailable() {
  {
    std::lock_guard lock(mutex_);
    ++pending_frames_;
  }
  condition_.notify_all();
}

void VideoCleanupGl::Run() {
  JNIEnv* env = jni_zero::AttachCurrentThreadWithName("TTCleanupGl");
  std::string error;
  const bool ok = Setup(env, &error);
  {
    std::lock_guard lock(mutex_);
    setup_done_ = true;
    setup_ok_ = ok;
    setup_error_ = error;
  }
  condition_.notify_all();
  if (ok) {
    std::unique_lock lock(mutex_);
    while (true) {
      condition_.wait(lock, [&] { return stop_ || pending_frames_ > 0; });
      if (stop_) {
        break;
      }
      // The SurfaceTexture keeps only the latest frame: one draw for all.
      const int frames = pending_frames_;
      pending_frames_ = 0;
      lock.unlock();
      DrawFrame(env, frames);
      lock.lock();
    }
  }
  Teardown(env);
  jni_zero::DetachFromVM();
}

bool VideoCleanupGl::Setup(JNIEnv* env, std::string* error) {
  Gl& gl = *gl_;
  SetCrashMarker("setup: EGL");
  gl.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (gl.display == EGL_NO_DISPLAY || !eglInitialize(gl.display, nullptr,
                                                     nullptr)) {
    *error = "EGL unavailable";
    return false;
  }
  const EGLint config_attributes[] = {
      EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
      EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
      EGL_RED_SIZE,        8,
      EGL_GREEN_SIZE,      8,
      EGL_BLUE_SIZE,       8,
      EGL_ALPHA_SIZE,      8,
      EGL_NONE};
  EGLConfig config = nullptr;
  EGLint count = 0;
  if (!eglChooseConfig(gl.display, config_attributes, &config, 1, &count) ||
      count < 1) {
    *error = "no OpenGL ES 3 configuration";
    return false;
  }
  const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3,
                                       EGL_NONE};
  gl.context = eglCreateContext(gl.display, config, EGL_NO_CONTEXT,
                                context_attributes);
  if (gl.context == EGL_NO_CONTEXT) {
    *error = "no OpenGL ES 3 context";
    return false;
  }
  gl.window = ANativeWindow_fromSurface(env, output_surface_.obj());
  if (!gl.window) {
    *error = "video surface unavailable";
    return false;
  }
  gl.window_width = width_.load();
  gl.window_height = height_.load();
  ANativeWindow_setBuffersGeometry(gl.window, gl.window_width,
                                   gl.window_height,
                                   WINDOW_FORMAT_RGBA_8888);
  gl.surface = eglCreateWindowSurface(gl.display, config, gl.window, nullptr);
  if (gl.surface == EGL_NO_SURFACE) {
    *error = "can't draw into the video surface (EGL error " +
             std::to_string(eglGetError()) + ")";
    return false;
  }
  if (!eglMakeCurrent(gl.display, gl.surface, gl.surface, gl.context)) {
    *error = "EGL context error";
    return false;
  }
  gl.presentation_time = reinterpret_cast<PresentationTimeFunction>(
      eglGetProcAddress("eglPresentationTimeANDROID"));
  if (!gl.presentation_time) {
    *error = "no frame timing (eglPresentationTimeANDROID)";
    return false;
  }

  SetCrashMarker("setup: shaders");
  GLuint vertex = CompileShader(GL_VERTEX_SHADER,
                                {kTizenTubeCleanupVertexShader}, error);
  if (!vertex) {
    return false;
  }
  gl.copy = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupOesHeader, kTizenTubeCleanupCommon,
                     kTizenTubeCleanupCopyShader},
                    error),
      error);
  gl.fused = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupOesHeader, kTizenTubeCleanupCommon,
                     kTizenTubeCleanupFusedShader},
                    error),
      error);
  glDeleteShader(vertex);
  if (!gl.copy || !gl.fused) {
    return false;
  }

  // The texture MediaCodec decodes into, wrapped in a SurfaceTexture (made
  // on this thread: it belongs to this context).
  SetCrashMarker("setup: surface texture");
  glGenTextures(1, &gl.source_texture);
  glBindTexture(GL_TEXTURE_EXTERNAL_OES, gl.source_texture);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S,
                  GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T,
                  GL_CLAMP_TO_EDGE);
  surface_texture_ = VideoSurfaceTextureBridge::CreateVideoSurfaceTexture(
      env, static_cast<int>(gl.source_texture));
  if (!surface_texture_) {
    *error = "SurfaceTexture unavailable";
    return false;
  }
  input_surface_ =
      VideoSurfaceTextureBridge::CreateSurface(env, surface_texture_);
  if (!input_surface_) {
    *error = "decoder surface unavailable";
    return false;
  }
  bridge_.SetOnFrameAvailableListener(env, surface_texture_);

  // Each program reads texture unit 0.
  for (GLuint program : {gl.copy, gl.fused}) {
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "u_source"), 0);
  }
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  if (glGetError() != GL_NO_ERROR) {
    *error = "OpenGL error during setup";
    return false;
  }
  SB_LOG(INFO) << "TizenTube cleanup: OpenGL ES filter ready ("
               << reinterpret_cast<const char*>(glGetString(GL_RENDERER))
               << ")";
  SetCrashMarker("waiting for the first frame");
  return true;
}

void VideoCleanupGl::Teardown(JNIEnv* env) {
  SetCrashMarker("teardown");
  Gl& gl = *gl_;
  if (surface_texture_) {
    bridge_.RemoveOnFrameAvailableListener(env, surface_texture_);
  }
  if (gl.display != EGL_NO_DISPLAY && gl.context != EGL_NO_CONTEXT &&
      gl.surface != EGL_NO_SURFACE) {
    eglMakeCurrent(gl.display, gl.surface, gl.surface, gl.context);
    for (GLuint program : {gl.copy, gl.fused}) {
      if (program) {
        glDeleteProgram(program);
      }
    }
    if (gl.source_texture) {
      glDeleteTextures(1, &gl.source_texture);
    }
  }
  input_surface_.Reset();
  surface_texture_.Reset();
  if (gl.display != EGL_NO_DISPLAY) {
    eglMakeCurrent(gl.display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                   EGL_NO_CONTEXT);
    if (gl.surface != EGL_NO_SURFACE) {
      eglDestroySurface(gl.display, gl.surface);
    }
    if (gl.context != EGL_NO_CONTEXT) {
      eglDestroyContext(gl.display, gl.context);
    }
    // No eglTerminate(): the display is shared with the rest of the app.
  }
  if (gl.window) {
    ANativeWindow_release(gl.window);
  }
  gl_.reset();
  SetCrashMarker(nullptr);
}

void VideoCleanupGl::Report(const std::string& status) {
  if (status != last_status_) {
    last_status_ = status;
    TizenTubeDebugStats::ReportVideoCleanup(status);
  }
}

void VideoCleanupGl::DrawFrame(JNIEnv* env, int frames) {
  Gl& gl = *gl_;
  // The first frames note each step, to tell where a crash happened.
  const bool traced = traced_frames_ < 3;
  if (traced) {
    traced_frames_++;
  }
  auto stage = [&](const char* name) {
    if (traced) {
      SetCrashMarker(name);
    }
  };
  stage("frame: update texture");
  // One update per frame MediaCodec gave, so that each of its buffers is
  // returned to it; the last one is drawn.
  for (int i = 0; i < std::max(1, frames); ++i) {
    if (!VideoSurfaceTextureBridge::TryUpdateTexImage(env, surface_texture_)) {
      if (!update_failed_) {
        update_failed_ = true;
        Report("error: the decoded frame couldn't be read");
      }
      return;
    }
  }

  {
    const double now_ms = NowMs();
    if (rate_window_start_ms_ == 0) {
      rate_window_start_ms_ = now_ms;
    }
    received_in_window_ += std::max(1, frames);
    drawn_in_window_++;
    const double window_ms = now_ms - rate_window_start_ms_;
    if (window_ms >= 2000) {
      // Drawn, given by MediaCodec (a frame replaced while waiting is not
      // seen), and the video's own rate from the decoder's input.
      const int64_t interval_us = frame_interval_us_.load();
      char text[96];
      snprintf(text, sizeof(text), ", drawn %.0f of %.0f frames/s",
               drawn_in_window_ * 1000.0 / window_ms,
               received_in_window_ * 1000.0 / window_ms);
      rates_ = text;
      if (interval_us > 0) {
        snprintf(text, sizeof(text), " (video %.0f fps)",
                 1000000.0 / interval_us);
        rates_ += text;
      }
      rate_window_start_ms_ = now_ms;
      received_in_window_ = 0;
      drawn_in_window_ = 0;
    }
  }

  const std::array<float, 16> transform =
      VideoSurfaceTextureBridge::GetTransformMatrix(env, surface_texture_);
  const int64_t timestamp_ns =
      VideoSurfaceTextureBridge::GetTimestampNs(env, surface_texture_);

  const int width = width_.load();
  const int height = height_.load();
  if (width != gl.window_width || height != gl.window_height) {
    ANativeWindow_setBuffersGeometry(gl.window, width, height,
                                     WINDOW_FORMAT_RGBA_8888);
    gl.window_width = width;
    gl.window_height = height;
  }

  const int level = GetVideoCleanupLevel();
  if (level != speed_.level()) {
    speed_.Start(level);
    if (level <= 0) {
      Report("off");
    }
  }
  // Never turned off for being slow (the user's choice): it stays at the
  // lightest level. After an OpenGL error it stays off for this video.
  int active_level = gl_failed_ ? 0 : std::min(3, speed_.active_level());
  glViewport(0, 0, width, height);
  glActiveTexture(GL_TEXTURE0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  glBindTexture(GL_TEXTURE_EXTERNAL_OES, gl.source_texture);
  // The cost is measured on one frame out of kTimedEvery only: waiting for
  // the GPU (glFinish) stops the CPU and GPU from working at the same time.
  constexpr int kTimedEvery = 6;
  frames_since_timed_ += std::max(1, frames);
  const bool timed = active_level > 0 && ++draws_ % kTimedEvery == 0;
  double elapsed_ms = 0;
  if (active_level > 0) {
    const VideoArtifactParams luma =
        MakeVideoArtifactParams(active_level, height, false,
                                VideoArtifactDepth::kEightBit,
                                VideoArtifactDepth::kEightBit);
    const VideoArtifactParams chroma =
        MakeVideoArtifactParams(active_level, height, true,
                                VideoArtifactDepth::kEightBit,
                                VideoArtifactDepth::kEightBit);
    // Texture reads cost the most on TV GPUs: the levels and the size set
    // how many (see MakeVideoArtifactParams).
    if (timed) {
      glFinish();
    }
    const double start_ms = NowMs();
    stage("frame: filter");
    // One pass, decoder texture -> video surface.
    glUseProgram(gl.fused);
    glUniformMatrix4fv(glGetUniformLocation(gl.fused, "u_transform"), 1,
                       GL_FALSE, transform.data());
    glUniform2f(glGetUniformLocation(gl.fused, "u_texel"), 1.f / width,
                1.f / height);
    glUniform3f(glGetUniformLocation(gl.fused, "u_luma"), luma.outer_weight,
                luma.sigma_range, static_cast<float>(luma.radius));
    glUniform3f(glGetUniformLocation(gl.fused, "u_chroma"),
                chroma.center_weight, chroma.sigma_range, chroma.sigma_guide);
    glUniform4f(glGetUniformLocation(gl.fused, "u_deband"),
                luma.deband_threshold, chroma.deband_threshold,
                luma.deband_radius,
                static_cast<float>(luma.deband_iterations));
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (timed) {
      stage("frame: finish");
      glFinish();
      elapsed_ms = NowMs() - start_ms;
    }
    const GLenum gl_error = glGetError();
    if (gl_error != GL_NO_ERROR) {
      gl_failed_ = true;
      char code[16];
      snprintf(code, sizeof(code), "0x%04x", gl_error);
      SB_LOG(WARNING) << "TizenTube cleanup: OpenGL error " << code;
      Report(std::string("stopped, OpenGL error ") + code +
             ": picture shown as decoded");
      active_level = 0;
    }
  }
  if (active_level <= 0) {
    stage("frame: copy");
    // Off, or after an error: the frame as decoded.
    glUseProgram(gl.copy);
    glUniformMatrix4fv(glGetUniformLocation(gl.copy, "u_transform"), 1,
                       GL_FALSE, transform.data());
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }

  stage("frame: swap");
  // Shown when MediaCodec would have shown it.
  if (timestamp_ns > 0) {
    gl.presentation_time(gl.display, gl.surface, timestamp_ns);
  }
  if (!eglSwapBuffers(gl.display, gl.surface)) {
    if (!swap_failed_) {
      swap_failed_ = true;
      SB_LOG(WARNING) << "TizenTube cleanup: eglSwapBuffers failed (EGL error "
                      << eglGetError() << ")";
    }
    return;
  }
  swap_failed_ = false;
  stage("running");

  if (active_level <= 0 || !timed) {
    return;
  }
  // The frames since the last measured one, for the frame rate.
  const int counted = frames_since_timed_;
  frames_since_timed_ = 0;
  speed_.SetKnownFrameIntervalMs(frame_interval_us_.load() / 1000.0);
  std::string change =
      speed_.OnFrame(elapsed_ms, 0, timestamp_ns / 1000, counted);
  if (!change.empty()) {
    SB_LOG(INFO) << "TizenTube cleanup: " << change;
    Report(change);
  } else if (speed_.ShouldRefreshStatus()) {
    Report(speed_.Status(Size(width, height) + " in 8 bits, OpenGL" +
                         rates_));
  }
}

}  // namespace starboard
