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

#import "starboard/tvos/shared/media/video_artifact_filter.h"

#import <CoreVideo/CVMetalTexture.h>
#import <CoreVideo/CVMetalTextureCache.h>
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <algorithm>
#include <cstdio>
#include <string>

#include "starboard/common/log.h"
#include "starboard/shared/starboard/player/filter/tizentube_debug_stats.h"
#include "starboard/shared/starboard/player/filter/video_upscale_settings.h"
#include "starboard/tvos/shared/media/video_artifact_filter_kernels.h"
#include "starboard/tvos/shared/media/video_artifact_filter_params.h"

namespace starboard {

namespace {

// The filter has to keep up with the video, with room left for the
// upscaler: when it takes more than this share of the time between two
// frames, on average, it goes one level lighter (off below the lightest).
constexpr double kMaxShareOfFrameTime = 0.75;
// Frames measured before deciding it is too slow.
constexpr int kFramesBeforeSpeedCheck = 60;
// The first frames are slow (GPU clocks and caches warming up): not counted.
constexpr int kWarmupFrames = 10;
// The status shown in the debug overlay is refreshed every this many frames.
constexpr int kStatusRefreshFrames = 30;
// 8-bit frames up to this height come out in 10 bits. Above, they stay in 8
// bits: a 10-bit 4K frame takes twice the memory of the decoder's, and up
// to 24 frames wait for display.
constexpr int kMaxTenBitHeight = 1440;
// Most output frames alive at once (waiting for display, being shown):
// past this, frames are shown as decoded rather than using more memory.
constexpr int kMaxOutputBuffers = 40;

const char* const kLevelNames[] = {"off", "light", "medium", "strong"};

bool IsTenBit(OSType format) {
  return format == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ||
         format == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
}

bool IsSupported(OSType format) {
  return IsTenBit(format) ||
         format == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange ||
         format == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
}

bool IsFullRange(OSType format) {
  return format == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange ||
         format == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
}

OSType OutputFormat(OSType input, bool ten_bit) {
  if (ten_bit) {
    return IsFullRange(input)
               ? kCVPixelFormatType_420YpCbCr10BiPlanarFullRange
               : kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange;
  }
  return IsFullRange(input) ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
                            : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange;
}

std::string FourCc(OSType format) {
  char text[5] = {static_cast<char>((format >> 24) & 0xff),
                  static_cast<char>((format >> 16) & 0xff),
                  static_cast<char>((format >> 8) & 0xff),
                  static_cast<char>(format & 0xff), 0};
  return text;
}

// "3.1", like the rest of the overlay.
std::string Decimal(double value) {
  char text[32];
  snprintf(text, sizeof(text), "%.1f", value);
  return text;
}

std::string Size(int width, int height) {
  return std::to_string(width) + "×" + std::to_string(height);
}

std::string Describe(NSError* error) {
  if (!error) {
    return "unknown error";
  }
  return std::string([error.domain UTF8String] ?: "") + " " +
         std::to_string(error.code);
}

// A plane of a pixel buffer as a Metal texture. Holds the CoreVideo
// texture, which must outlive the GPU work.
struct PlaneTexture {
  CVMetalTextureRef ref = nullptr;
  id<MTLTexture> texture = nil;

  PlaneTexture() = default;
  PlaneTexture(const PlaneTexture&) = delete;
  PlaneTexture& operator=(const PlaneTexture&) = delete;
  ~PlaneTexture() {
    texture = nil;
    if (ref) {
      CFRelease(ref);
    }
  }

  bool Create(CVMetalTextureCacheRef cache,
              CVPixelBufferRef buffer,
              size_t plane,
              bool ten_bit,
              bool writable) {
    const MTLPixelFormat format =
        plane == 0 ? (ten_bit ? MTLPixelFormatR16Unorm : MTLPixelFormatR8Unorm)
                   : (ten_bit ? MTLPixelFormatRG16Unorm
                              : MTLPixelFormatRG8Unorm);
    NSDictionary* attributes = @{
      (id)kCVMetalTextureUsage : @(
          writable ? MTLTextureUsageShaderWrite : MTLTextureUsageShaderRead),
    };
    CVReturn result = CVMetalTextureCacheCreateTextureFromImage(
        kCFAllocatorDefault, cache, buffer,
        (__bridge CFDictionaryRef)attributes, format,
        CVPixelBufferGetWidthOfPlane(buffer, plane),
        CVPixelBufferGetHeightOfPlane(buffer, plane), plane, &ref);
    if (result != kCVReturnSuccess || !ref) {
      ref = nullptr;
      return false;
    }
    texture = CVMetalTextureGetTexture(ref);
    return texture != nil;
  }
};

}  // namespace

struct VideoArtifactFilter::State {
  // Metal, set up with the first frame.
  bool setup_tried = false;
  std::string setup_error;
  id<MTLDevice> device = nil;
  id<MTLCommandQueue> queue = nil;
  id<MTLComputePipelineState> smooth_luma = nil;
  id<MTLComputePipelineState> guide = nil;
  id<MTLComputePipelineState> smooth_chroma = nil;
  id<MTLComputePipelineState> deband_luma = nil;
  id<MTLComputePipelineState> deband_chroma = nil;
  CVMetalTextureCacheRef cache = nullptr;

  // Output frames and work textures, for the current size and format.
  CVPixelBufferPoolRef pool = nullptr;
  int pool_width = 0;
  int pool_height = 0;
  OSType pool_format = 0;
  id<MTLTexture> smoothed_luma = nil;
  id<MTLTexture> smoothed_chroma = nil;
  id<MTLTexture> guide_texture = nil;

  // The current stream (size, formats, level): speed is measured for it,
  // a stream found too slow goes down one level at a time, and below the
  // lightest level stays unfiltered.
  int width = 0;
  int height = 0;
  OSType input_format = 0;
  OSType output_format = 0;
  int level = -1;
  int active_level = -1;
  std::string lowered_from;
  bool too_slow = false;
  int frames = 0;
  double average_ms = 0;
  double gpu_ms = 0;
  double frame_interval_ms = 0;
  CMTime last_time = kCMTimeInvalid;
  int64_t frames_since_flush = 0;

  std::string last_status;

  ~State() {
    ReleasePool();
    if (cache) {
      CFRelease(cache);
      cache = nullptr;
    }
  }

  void Report(const std::string& status) {
    if (status != last_status) {
      last_status = status;
      TizenTubeDebugStats::ReportVideoCleanup(status);
    }
  }

  void ReleasePool() {
    if (pool) {
      CVPixelBufferPoolRelease(pool);
      pool = nullptr;
    }
    pool_width = pool_height = 0;
    pool_format = 0;
    smoothed_luma = nil;
    smoothed_chroma = nil;
    guide_texture = nil;
  }

  id<MTLComputePipelineState> Pipeline(id<MTLLibrary> library,
                                       NSString* name) {
    id<MTLFunction> function = [library newFunctionWithName:name];
    if (!function) {
      setup_error = std::string("function ") + [name UTF8String] +
                    " not found";
      return nil;
    }
    NSError* error = nil;
    id<MTLComputePipelineState> pipeline =
        [device newComputePipelineStateWithFunction:function error:&error];
    if (!pipeline) {
      setup_error = "pipeline " + std::string([name UTF8String]) + " (" +
                    Describe(error) + ")";
    }
    return pipeline;
  }

  // Compiles the kernels, once. False, with |setup_error|, when it can't.
  bool Setup() {
    if (setup_tried) {
      return setup_error.empty();
    }
    setup_tried = true;
    device = MTLCreateSystemDefaultDevice();
    if (!device) {
      setup_error = "no Metal GPU";
      return false;
    }
    queue = [device newCommandQueue];
    NSString* source = [@"#include <metal_stdlib>\nusing namespace metal;\n"
        stringByAppendingString:
            [NSString stringWithUTF8String:kVideoArtifactFilterKernels]];
    NSError* error = nil;
    // Takes a moment (tens of ms), once per launch.
    id<MTLLibrary> library = [device newLibraryWithSource:source
                                                  options:nil
                                                    error:&error];
    if (!library) {
      setup_error = "shader compilation failed (" +
                    Describe(error) + ")";
      SB_LOG(ERROR) << "TizenTube cleanup: "
                    << [[error localizedDescription] UTF8String];
      return false;
    }
    smooth_luma = Pipeline(library, @"ttc_smooth_luma");
    guide = Pipeline(library, @"ttc_guide");
    smooth_chroma = Pipeline(library, @"ttc_smooth_chroma");
    deband_luma = Pipeline(library, @"ttc_deband_luma");
    deband_chroma = Pipeline(library, @"ttc_deband_chroma");
    if (!smooth_luma || !guide || !smooth_chroma || !deband_luma ||
        !deband_chroma) {
      return false;
    }
    CVReturn result = CVMetalTextureCacheCreate(kCFAllocatorDefault, NULL,
                                                device, NULL, &cache);
    if (result != kCVReturnSuccess || !cache) {
      cache = nullptr;
      setup_error = "texture cache (" + std::to_string(result) + ")";
      return false;
    }
    return true;
  }

  // Output pool and work textures for |width|×|height| frames of |format|.
  bool PrepareBuffers(int buffer_width, int buffer_height, OSType format,
                      size_t chroma_width, size_t chroma_height) {
    if (pool && pool_width == buffer_width && pool_height == buffer_height &&
        pool_format == format) {
      return true;
    }
    ReleasePool();
    NSDictionary* attributes = @{
      (id)kCVPixelBufferWidthKey : @(buffer_width),
      (id)kCVPixelBufferHeightKey : @(buffer_height),
      (id)kCVPixelBufferPixelFormatTypeKey : @(format),
      (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
      (id)kCVPixelBufferMetalCompatibilityKey : @YES,
    };
    CVReturn result = CVPixelBufferPoolCreate(
        kCFAllocatorDefault, NULL, (__bridge CFDictionaryRef)attributes,
        &pool);
    if (result != kCVReturnSuccess || !pool) {
      pool = nullptr;
      return false;
    }
    MTLTextureDescriptor* luma = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Float
                                     width:buffer_width
                                    height:buffer_height
                                 mipmapped:NO];
    luma.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    luma.storageMode = MTLStorageModePrivate;
    MTLTextureDescriptor* chroma = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatRG32Float
                                     width:chroma_width
                                    height:chroma_height
                                 mipmapped:NO];
    chroma.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    chroma.storageMode = MTLStorageModePrivate;
    smoothed_luma = [device newTextureWithDescriptor:luma];
    smoothed_chroma = [device newTextureWithDescriptor:chroma];
    MTLTextureDescriptor* guide_descriptor = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Float
                                     width:chroma_width
                                    height:chroma_height
                                 mipmapped:NO];
    guide_descriptor.usage =
        MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    guide_descriptor.storageMode = MTLStorageModePrivate;
    guide_texture = [device newTextureWithDescriptor:guide_descriptor];
    if (!smoothed_luma || !smoothed_chroma || !guide_texture) {
      ReleasePool();
      return false;
    }
    pool_width = buffer_width;
    pool_height = buffer_height;
    pool_format = format;
    return true;
  }

  void StartStream(int new_width, int new_height, OSType input,
                   OSType output, int new_level) {
    width = new_width;
    height = new_height;
    input_format = input;
    output_format = output;
    level = new_level;
    active_level = new_level;
    lowered_from.clear();
    too_slow = false;
    frame_interval_ms = 0;
    last_time = kCMTimeInvalid;
    RestartSpeedCheck();
  }

  void RestartSpeedCheck() {
    frames = 0;
    average_ms = 0;
    gpu_ms = 0;
  }

  // Too slow at the current level: one level lighter, or off below the
  // lightest. Returns the status to show.
  std::string StepDown() {
    const std::string why = "too slow (" + Decimal(average_ms) +
                            " ms/frame for " + Decimal(frame_interval_ms) +
                            " ms between frames)";
    if (active_level > 1) {
      if (lowered_from.empty()) {
        lowered_from = kLevelNames[active_level];
      }
      active_level--;
      RestartSpeedCheck();
      return "lowered to " + std::string(kLevelNames[active_level]) + ", " +
             why;
    }
    too_slow = true;
    return "stopped, " + why;
  }

  // Updates the speed measurements; false when the filter can't keep up.
  bool MeasureSpeed(double elapsed_ms, double gpu_elapsed_ms, CMTime time) {
    frames++;
    if (frames > kWarmupFrames) {
      const bool first = frames == kWarmupFrames + 1;
      average_ms = first ? elapsed_ms : average_ms * 0.95 + elapsed_ms * 0.05;
      gpu_ms = first ? gpu_elapsed_ms : gpu_ms * 0.95 + gpu_elapsed_ms * 0.05;
    }
    if (CMTIME_IS_VALID(last_time) && CMTIME_IS_VALID(time)) {
      double interval =
          CMTimeGetSeconds(CMTimeSubtract(time, last_time)) * 1000;
      // Ignores seeks and gaps.
      if (interval > 0 && interval < 200) {
        frame_interval_ms = frame_interval_ms == 0
                                ? interval
                                : frame_interval_ms * 0.95 + interval * 0.05;
      }
    }
    last_time = time;
    return frames < kFramesBeforeSpeedCheck || frame_interval_ms <= 0 ||
           average_ms <= frame_interval_ms * kMaxShareOfFrameTime;
  }

  std::string ActiveStatus() const {
    std::string status = std::string(kLevelNames[active_level]) + " · " +
                         Size(width, height) + " in " +
                         (IsTenBit(output_format) ? "10" : "8") + " bits";
    if (frames > kWarmupFrames) {
      status += " (" + Decimal(average_ms) + " ms/frame, GPU " +
                Decimal(gpu_ms) + " ms)";
    }
    if (!lowered_from.empty()) {
      status += ", lowered from " + lowered_from + " to keep up";
    }
    return status;
  }

  void Dispatch(id<MTLComputeCommandEncoder> encoder,
                id<MTLComputePipelineState> pipeline,
                NSUInteger grid_width,
                NSUInteger grid_height) {
    const NSUInteger side =
        pipeline.maxTotalThreadsPerThreadgroup >= 256 ? 16 : 8;
    [encoder setComputePipelineState:pipeline];
    [encoder dispatchThreadgroups:MTLSizeMake((grid_width + side - 1) / side,
                                              (grid_height + side - 1) / side,
                                              1)
            threadsPerThreadgroup:MTLSizeMake(side, side, 1)];
  }
};

VideoArtifactFilter::VideoArtifactFilter() : state_(new State) {}

VideoArtifactFilter::~VideoArtifactFilter() = default;

CVPixelBufferRef VideoArtifactFilter::Process(CVPixelBufferRef source,
                                              CMTime presentation_time,
                                              bool allow_ten_bit) {
  State& s = *state_;
  const int level = GetVideoCleanupLevel();
  if (level <= 0) {
    s.Report("off");
    return nullptr;
  }
  if (!source) {
    return nullptr;
  }
  const OSType input = CVPixelBufferGetPixelFormatType(source);
  if (!IsSupported(input) || CVPixelBufferGetPlaneCount(source) != 2) {
    s.Report("format " + FourCc(input) + " not supported");
    return nullptr;
  }
  const int width = static_cast<int>(CVPixelBufferGetWidth(source));
  const int height = static_cast<int>(CVPixelBufferGetHeight(source));
  const bool input_ten_bit = IsTenBit(input);
  const bool output_ten_bit =
      input_ten_bit || (allow_ten_bit && height <= kMaxTenBitHeight);
  const OSType output = OutputFormat(input, output_ten_bit);
  if (width != s.width || height != s.height || input != s.input_format ||
      output != s.output_format || level != s.level) {
    s.StartStream(width, height, input, output, level);
  }
  if (s.too_slow) {
    return nullptr;
  }
  if (!s.Setup()) {
    s.Report(s.setup_error);
    return nullptr;
  }

  const size_t chroma_width = CVPixelBufferGetWidthOfPlane(source, 1);
  const size_t chroma_height = CVPixelBufferGetHeightOfPlane(source, 1);
  if (!s.PrepareBuffers(width, height, output, chroma_width,
                        chroma_height)) {
    s.Report("not enough memory for " + Size(width, height));
    return nullptr;
  }
  CVPixelBufferRef destination = nullptr;
  NSDictionary* limit = @{
    (id)kCVPixelBufferPoolAllocationThresholdKey : @(kMaxOutputBuffers),
  };
  CVReturn result = CVPixelBufferPoolCreatePixelBufferWithAuxAttributes(
      kCFAllocatorDefault, s.pool, (__bridge CFDictionaryRef)limit,
      &destination);
  if (result != kCVReturnSuccess || !destination) {
    // Out of buffers for a moment: show this frame as it is.
    return nullptr;
  }

  const int64_t start_ns = TizenTubeDebugStats::MonotonicNowNs();
  const VideoArtifactDepth in_depth = input_ten_bit
                                          ? VideoArtifactDepth::kTenBitIn16
                                          : VideoArtifactDepth::kEightBit;
  const VideoArtifactDepth out_depth = output_ten_bit
                                           ? VideoArtifactDepth::kTenBitIn16
                                           : VideoArtifactDepth::kEightBit;
  const VideoArtifactParams luma_params =
      MakeVideoArtifactParams(s.active_level, height, false, in_depth,
                              out_depth);
  const VideoArtifactParams chroma_params =
      MakeVideoArtifactParams(s.active_level, height, true, in_depth,
                              out_depth);

  bool ok = false;
  double gpu_elapsed_ms = 0;
  std::string error_text;
  {
    PlaneTexture in_luma;
    PlaneTexture in_chroma;
    PlaneTexture out_luma;
    PlaneTexture out_chroma;
    if (!in_luma.Create(s.cache, source, 0, input_ten_bit, false) ||
        !in_chroma.Create(s.cache, source, 1, input_ten_bit, false) ||
        !out_luma.Create(s.cache, destination, 0, output_ten_bit, true) ||
        !out_chroma.Create(s.cache, destination, 1, output_ten_bit, true)) {
      error_text = "textures unavailable";
    } else {
      @autoreleasepool {
        id<MTLCommandBuffer> commands = [s.queue commandBuffer];
        id<MTLComputeCommandEncoder> encoder =
            [commands computeCommandEncoder];
        // 1. Smoothing, luma then chroma (guided by the decoded luma, brought
        // to the chroma size once instead of at every chroma tap).
        [encoder setTexture:in_luma.texture atIndex:0];
        [encoder setTexture:s.smoothed_luma atIndex:1];
        [encoder setBytes:&luma_params length:sizeof(luma_params) atIndex:0];
        s.Dispatch(encoder, s.smooth_luma, width, height);
        [encoder setTexture:in_luma.texture atIndex:0];
        [encoder setTexture:s.guide_texture atIndex:1];
        [encoder setBytes:&chroma_params
                   length:sizeof(chroma_params)
                  atIndex:0];
        s.Dispatch(encoder, s.guide, chroma_width, chroma_height);
        [encoder setTexture:in_chroma.texture atIndex:0];
        [encoder setTexture:s.smoothed_chroma atIndex:1];
        [encoder setTexture:s.guide_texture atIndex:2];
        s.Dispatch(encoder, s.smooth_chroma, chroma_width, chroma_height);
        // 2. Deband and rounding to the output.
        [encoder setTexture:s.smoothed_luma atIndex:0];
        [encoder setTexture:out_luma.texture atIndex:1];
        [encoder setBytes:&luma_params length:sizeof(luma_params) atIndex:0];
        s.Dispatch(encoder, s.deband_luma, width, height);
        [encoder setTexture:s.smoothed_chroma atIndex:0];
        [encoder setTexture:out_chroma.texture atIndex:1];
        [encoder setBytes:&chroma_params
                   length:sizeof(chroma_params)
                  atIndex:0];
        s.Dispatch(encoder, s.deband_chroma, chroma_width, chroma_height);
        [encoder endEncoding];
        [commands commit];
        // The decoder's callback waits, like it does for the upscaler.
        [commands waitUntilCompleted];
        if (commands.status == MTLCommandBufferStatusCompleted) {
          ok = true;
          gpu_elapsed_ms =
              (commands.GPUEndTime - commands.GPUStartTime) * 1000.0;
        } else {
          error_text = "GPU error (" + Describe(commands.error) + ")";
        }
      }
    }
  }
  // Textures made from pixel buffers are kept in the cache until flushed.
  if (++s.frames_since_flush >= 60) {
    s.frames_since_flush = 0;
    CVMetalTextureCacheFlush(s.cache, 0);
  }
  const double elapsed_ms =
      (TizenTubeDebugStats::MonotonicNowNs() - start_ns) / 1e6;

  if (!ok) {
    CVPixelBufferRelease(destination);
    SB_LOG(WARNING) << "TizenTube cleanup: " << error_text;
    s.Report(error_text);
    return nullptr;
  }
  // Color space, transfer function and HDR metadata of the source.
  CVBufferPropagateAttachments(source, destination);

  if (!s.MeasureSpeed(elapsed_ms, gpu_elapsed_ms, presentation_time)) {
    const std::string why = s.StepDown();
    SB_LOG(INFO) << "TizenTube cleanup: " << why;
    s.Report(why);
    // This frame is done: show it.
    return destination;
  }
  if ((s.frames == 1 && s.lowered_from.empty()) ||
      s.frames % kStatusRefreshFrames == 0) {
    s.Report(s.ActiveStatus());
  }
  return destination;
}

}  // namespace starboard
