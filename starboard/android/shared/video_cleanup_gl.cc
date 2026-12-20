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
  GLuint convert = 0;
  GLuint copy = 0;
  GLuint smooth = 0;
  GLuint deband = 0;
  GLuint present = 0;

  // Work textures (Y'CbCr, then smoothed) and their framebuffers.
  GLenum work_format = 0;
  GLenum work_type = 0;
  int work_width = 0;
  int work_height = 0;
  GLuint ycc = 0;
  GLuint smoothed = 0;
  GLuint output = 0;
  GLuint ycc_target = 0;
  GLuint smoothed_target = 0;
  GLuint output_target = 0;

  // Size of the window's buffers.
  int window_width = 0;
  int window_height = 0;

  void ReleaseTextures() {
    for (GLuint* target : {&ycc_target, &smoothed_target, &output_target}) {
      if (*target) {
        glDeleteFramebuffers(1, target);
        *target = 0;
      }
    }
    for (GLuint* texture : {&ycc, &smoothed, &output}) {
      if (*texture) {
        glDeleteTextures(1, texture);
        *texture = 0;
      }
    }
    work_width = work_height = 0;
  }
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

  const char* extensions =
      reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
  // Half floats: whole code values stay exact, at half the memory traffic.
  // Either extension makes RGBA16F renderable.
  if (extensions && (strstr(extensions, "GL_EXT_color_buffer_float") ||
                     strstr(extensions, "GL_EXT_color_buffer_half_float"))) {
    gl.work_format = GL_RGBA16F;
    gl.work_type = GL_HALF_FLOAT;
  } else {
    *error = "no float render targets on this GPU";
    return false;
  }

  SetCrashMarker("setup: shaders");
  GLuint vertex = CompileShader(GL_VERTEX_SHADER,
                                {kTizenTubeCleanupVertexShader}, error);
  if (!vertex) {
    return false;
  }
  gl.convert = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupOesHeader, kTizenTubeCleanupCommon,
                     kTizenTubeCleanupConvertShader},
                    error),
      error);
  gl.copy = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupOesHeader, kTizenTubeCleanupCommon,
                     kTizenTubeCleanupCopyShader},
                    error),
      error);
  gl.smooth = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupHeader, kTizenTubeCleanupCommon,
                     kTizenTubeCleanupSmoothShader},
                    error),
      error);
  gl.deband = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupHeader, kTizenTubeCleanupCommon,
                     kTizenTubeCleanupDebandShader},
                    error),
      error);
  gl.present = LinkProgram(
      vertex,
      CompileShader(GL_FRAGMENT_SHADER,
                    {kTizenTubeCleanupHeader, kTizenTubeCleanupPresentShader},
                    error),
      error);
  glDeleteShader(vertex);
  if (!gl.convert || !gl.copy || !gl.smooth || !gl.deband || !gl.present) {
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
  for (GLuint program : {gl.convert, gl.copy}) {
    glUseProgram(program);
    glUniform1i(glGetUniformLocation(program, "u_source"), 0);
  }
  glUseProgram(gl.smooth);
  glUniform1i(glGetUniformLocation(gl.smooth, "u_ycc"), 0);
  glUseProgram(gl.deband);
  glUniform1i(glGetUniformLocation(gl.deband, "u_smoothed"), 0);
  glUseProgram(gl.present);
  glUniform1i(glGetUniformLocation(gl.present, "u_frame"), 0);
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
    gl.ReleaseTextures();
    for (GLuint program :
         {gl.convert, gl.copy, gl.smooth, gl.deband, gl.present}) {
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

bool VideoCleanupGl::PrepareTextures(int width, int height) {
  Gl& gl = *gl_;
  if (gl.ycc && gl.work_width == width && gl.work_height == height) {
    return true;
  }
  gl.ReleaseTextures();
  GLuint textures[3] = {};
  GLuint targets[3] = {};
  glGenTextures(3, textures);
  glGenFramebuffers(3, targets);
  bool complete = true;
  for (int i = 0; i < 3; ++i) {
    glBindTexture(GL_TEXTURE_2D, textures[i]);
    // Y'CbCr and smoothed: half floats. Output: the 8-bit frame.
    if (i < 2) {
      glTexImage2D(GL_TEXTURE_2D, 0, gl.work_format, width, height, 0,
                   GL_RGBA, gl.work_type, nullptr);
    } else {
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA,
                   GL_UNSIGNED_BYTE, nullptr);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebuffer(GL_FRAMEBUFFER, targets[i]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                           GL_TEXTURE_2D, textures[i], 0);
    complete = complete && glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
                               GL_FRAMEBUFFER_COMPLETE;
  }
  gl.ycc = textures[0];
  gl.smoothed = textures[1];
  gl.output = textures[2];
  gl.ycc_target = targets[0];
  gl.smoothed_target = targets[1];
  gl.output_target = targets[2];
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!complete) {
    gl.ReleaseTextures();
    return false;
  }
  gl.work_width = width;
  gl.work_height = height;
  return true;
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
  // Still too slow at the lightest level: frames would be skipped (the
  // video would judder), so they are shown as decoded.
  // After an OpenGL error the cleanup stays off for this video.
  int active_level = speed_.too_slow() || gl_failed_
                         ? 0
                         : std::min(3, speed_.active_level());
  stage("frame: textures");
  if (active_level > 0 && !PrepareTextures(width, height)) {
    Report("not enough GPU memory for " + Size(width, height));
    active_level = 0;
  }

  glViewport(0, 0, width, height);
  glActiveTexture(GL_TEXTURE0);
  double elapsed_ms = 0;
  if (active_level > 0) {
    const double start_ms = NowMs();
    const VideoArtifactParams luma =
        MakeVideoArtifactParams(active_level, height, false,
                                VideoArtifactDepth::kEightBit,
                                VideoArtifactDepth::kEightBit);
    const VideoArtifactParams chroma =
        MakeVideoArtifactParams(active_level, height, true,
                                VideoArtifactDepth::kEightBit,
                                VideoArtifactDepth::kEightBit);
    // Texture reads cost the most on TV GPUs: smaller windows and fewer
    // deband directions at the lighter levels.
    //                                    Light Medium Strong
    static constexpr float kLumaRadius[] = {0.f, 1.f, 2.f, 2.f};
    static constexpr float kChromaRadius[] = {0.f, 1.f, 1.f, 2.f};
    static constexpr float kDebandIterations[] = {0.f, 2.f, 3.f, 4.f};
    stage("frame: convert");
    // 1. Decoded frame -> Y'CbCr.
    glBindFramebuffer(GL_FRAMEBUFFER, gl.ycc_target);
    glUseProgram(gl.convert);
    glUniformMatrix4fv(glGetUniformLocation(gl.convert, "u_transform"), 1,
                       GL_FALSE, transform.data());
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, gl.source_texture);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    stage("frame: smooth");
    // 2. Smoothing.
    glBindFramebuffer(GL_FRAMEBUFFER, gl.smoothed_target);
    glUseProgram(gl.smooth);
    glUniform3f(glGetUniformLocation(gl.smooth, "u_luma"), luma.sigma_space,
                luma.sigma_range, kLumaRadius[active_level]);
    glUniform4f(glGetUniformLocation(gl.smooth, "u_chroma"),
                chroma.sigma_space, chroma.sigma_range, chroma.sigma_guide,
                kChromaRadius[active_level]);
    glBindTexture(GL_TEXTURE_2D, gl.ycc);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    stage("frame: deband");
    // 3. Deband, off screen.
    glBindFramebuffer(GL_FRAMEBUFFER, gl.output_target);
    glUseProgram(gl.deband);
    glUniform4f(glGetUniformLocation(gl.deband, "u_deband"),
                luma.deband_threshold, chroma.deband_threshold,
                luma.deband_radius, kDebandIterations[active_level]);
    glBindTexture(GL_TEXTURE_2D, gl.smoothed);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // The filter's cost, without the wait for a free buffer of the screen.
    stage("frame: finish");
    glFinish();
    elapsed_ms = NowMs() - start_ms;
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
  stage(active_level > 0 ? "frame: present" : "frame: copy");
  if (active_level > 0) {
    // 4. Into the video surface.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glUseProgram(gl.present);
    glBindTexture(GL_TEXTURE_2D, gl.output);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  } else {
    // Off, or too slow: the frame as decoded.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glUseProgram(gl.copy);
    glUniformMatrix4fv(glGetUniformLocation(gl.copy, "u_transform"), 1,
                       GL_FALSE, transform.data());
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, gl.source_texture);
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

  if (active_level <= 0) {
    return;
  }
  std::string change =
      speed_.OnFrame(elapsed_ms, 0, timestamp_ns / 1000, frames);
  if (!change.empty()) {
    if (speed_.too_slow()) {
      change += ": picture shown as decoded";
    }
    SB_LOG(INFO) << "TizenTube cleanup: " << change;
    Report(change);
  } else if (speed_.ShouldRefreshStatus()) {
    Report(speed_.Status(Size(width, height) + " in 8 bits, OpenGL"));
  }
}

}  // namespace starboard
