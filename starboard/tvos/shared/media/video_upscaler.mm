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

#import "starboard/tvos/shared/media/video_upscaler.h"

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "starboard/common/log.h"
#include "starboard/shared/starboard/player/filter/tizentube_debug_stats.h"
#include "starboard/shared/starboard/player/filter/video_upscale_settings.h"

// The VTFrameProcessor API (tvOS 26 SDK), declared here so that this file
// builds with any SDK: the classes are looked up by name at run time.
@protocol TTCVTLowLatencySuperResolutionScalerConfiguration <NSObject>
+ (BOOL)isSupported;
+ (NSArray<NSNumber*>*)supportedScaleFactorsForFrameWidth:(NSInteger)frameWidth
                                              frameHeight:
                                                  (NSInteger)frameHeight;
- (instancetype)initWithFrameWidth:(NSInteger)frameWidth
                       frameHeight:(NSInteger)frameHeight
                       scaleFactor:(float)scaleFactor;
@property(nonatomic, readonly)
    NSDictionary<NSString*, id>* destinationPixelBufferAttributes;
@property(nonatomic, readonly) NSArray<NSNumber*>* frameSupportedPixelFormats;
@end

@protocol TTCVTFrameProcessor <NSObject>
- (BOOL)startSessionWithConfiguration:(id)configuration
                                error:(NSError**)error;
- (BOOL)processWithParameters:(id)parameters error:(NSError**)error;
- (void)endSession;
@end

@protocol TTCVTFrameProcessorFrame <NSObject>
- (instancetype)initWithBuffer:(CVPixelBufferRef)buffer
         presentationTimeStamp:(CMTime)presentationTimeStamp;
@end

@protocol TTCVTLowLatencySuperResolutionScalerParameters <NSObject>
- (instancetype)initWithSourceFrame:(id)sourceFrame
                   destinationFrame:(id)destinationFrame;
@end

namespace starboard {

namespace {

// Screen height in pixels, read on the main thread. 2160 until then: the
// Apple TV 4K's usual output.
std::atomic<int> g_screen_height{2160};

void RefreshScreenHeight() {
  dispatch_async(dispatch_get_main_queue(), ^{
    CGRect bounds = [UIScreen mainScreen].nativeBounds;
    int height = static_cast<int>(
        std::lround(std::min(bounds.size.width, bounds.size.height)));
    if (height > 0) {
      g_screen_height.store(height);
    }
  });
}

// Upscaling has to keep up with the video: it is stopped when it takes more
// than this share of the time between two frames, on average.
constexpr double kMaxShareOfFrameTime = 0.75;
// Frames measured before deciding it is too slow.
constexpr int kFramesBeforeSpeedCheck = 60;
// The status shown in the debug overlay is refreshed every this many frames.
constexpr int kStatusRefreshFrames = 30;

std::string FourCc(OSType format) {
  char text[5] = {static_cast<char>((format >> 24) & 0xff),
                  static_cast<char>((format >> 16) & 0xff),
                  static_cast<char>((format >> 8) & 0xff),
                  static_cast<char>(format & 0xff), 0};
  return text;
}

bool IsTenBit(OSType format) {
  return format == kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange ||
         format == kCVPixelFormatType_420YpCbCr10BiPlanarFullRange;
}

// "3,1": decimal comma, like the rest of the overlay.
std::string Decimal(double value) {
  char text[32];
  snprintf(text, sizeof(text), "%.1f", value);
  std::string result = text;
  std::replace(result.begin(), result.end(), '.', ',');
  return result;
}

std::string Size(int width, int height) {
  return std::to_string(width) + "×" + std::to_string(height);
}

std::string Describe(NSError* error) {
  if (!error) {
    return "erreur inconnue";
  }
  return std::string([error.domain UTF8String] ?: "") + " " +
         std::to_string(error.code);
}

}  // namespace

struct VideoUpscaler::State {
  // What the current scaler was made for; a change makes a new one.
  int source_width = 0;
  int source_height = 0;
  OSType source_format = 0;
  int screen_height = 0;
  // Whether that configuration upscales. When false, |reason| says why.
  bool active = false;
  std::string reason;

  id<TTCVTFrameProcessor> processor = nil;
  float factor = 0;
  int output_width = 0;
  int output_height = 0;
  CVPixelBufferPoolRef pool = nullptr;

  // Speed.
  int frames = 0;
  double average_ms = 0;
  double frame_interval_ms = 0;
  CMTime last_time = kCMTimeInvalid;

  std::string last_status;

  ~State() { Teardown(); }

  void Teardown() {
    if (processor) {
      [processor endSession];
      processor = nil;
    }
    if (pool) {
      CVPixelBufferPoolRelease(pool);
      pool = nullptr;
    }
    active = false;
    factor = 0;
    frames = 0;
    average_ms = 0;
    frame_interval_ms = 0;
    last_time = kCMTimeInvalid;
  }

  void Report(const std::string& status) {
    if (status != last_status) {
      last_status = status;
      TizenTubeDebugStats::ReportVideoUpscale(status);
    }
  }

  void Stop(const std::string& why) {
    SB_LOG(INFO) << "TizenTube upscale: off for " << Size(source_width,
                                                          source_height)
                 << ": " << why;
    Teardown();
    reason = why;
  }

  // Sets up a scaler for |width|×|height| frames of |format|. Leaves
  // |active| false, with a |reason|, when it can't or shouldn't.
  void Configure(int width, int height, OSType format) {
    Teardown();
    source_width = width;
    source_height = height;
    source_format = format;
    screen_height = g_screen_height.load();
    reason.clear();

    Class<TTCVTLowLatencySuperResolutionScalerConfiguration>
        configuration_class =
            (Class<TTCVTLowLatencySuperResolutionScalerConfiguration>)
                NSClassFromString(
                    @"VTLowLatencySuperResolutionScalerConfiguration");
    Class processor_class = NSClassFromString(@"VTFrameProcessor");
    if (!configuration_class || !processor_class ||
        !NSClassFromString(@"VTFrameProcessorFrame") ||
        !NSClassFromString(@"VTLowLatencySuperResolutionScalerParameters")) {
      reason = "indisponible, tvOS 26 ou plus requis";
      return;
    }
    if (![configuration_class isSupported]) {
      reason = "non pris en charge par cet appareil";
      return;
    }
    if (height >= screen_height) {
      reason = "inutile, " + Size(width, height) +
               " couvre déjà l'écran (" + std::to_string(screen_height) +
               "p)";
      return;
    }

    std::vector<float> factors;
    for (NSNumber* factor_number : [configuration_class
             supportedScaleFactorsForFrameWidth:width
                                    frameHeight:height]) {
      factors.push_back(factor_number.floatValue);
    }
    float chosen = ChooseVideoUpscaleFactor(height, screen_height, factors);
    if (chosen <= 1.f) {
      std::string list;
      for (float f : factors) {
        list += (list.empty() ? "x" : ", x") + Decimal(f);
      }
      reason = "aucun facteur adapté pour " + Size(width, height) + " (" +
               (list.empty() ? "taille non prise en charge" : list) + ")";
      return;
    }

    id<TTCVTLowLatencySuperResolutionScalerConfiguration> configuration =
        [(id<TTCVTLowLatencySuperResolutionScalerConfiguration>)[
            (Class)configuration_class alloc] initWithFrameWidth:width
                                                      frameHeight:height
                                                      scaleFactor:chosen];
    if (!configuration) {
      reason = "configuration refusée pour " + Size(width, height);
      return;
    }
    bool format_supported = false;
    for (NSNumber* supported in configuration.frameSupportedPixelFormats) {
      if (supported.unsignedIntValue == format) {
        format_supported = true;
      }
    }
    if (!format_supported) {
      // The decoder gives 8-bit NV12 for SDR and 10-bit for HDR; converting
      // HDR to a format the scaler takes would lose the HDR.
      reason = std::string("format ") + FourCc(format) +
               (IsTenBit(format) ? " (HDR 10 bits)" : "") +
               " non pris en charge";
      return;
    }

    id<TTCVTFrameProcessor> new_processor =
        (id<TTCVTFrameProcessor>)[[processor_class alloc] init];
    NSError* error = nil;
    // May load the model: takes longer than one frame, once.
    if (![new_processor startSessionWithConfiguration:configuration
                                                error:&error]) {
      reason = "démarrage impossible (" + Describe(error) + ")";
      return;
    }

    output_width = static_cast<int>(std::lround(width * chosen));
    output_height = static_cast<int>(std::lround(height * chosen));
    NSMutableDictionary* attributes = [NSMutableDictionary
        dictionaryWithDictionary:configuration.destinationPixelBufferAttributes
                                     ?: @{}];
    attributes[(id)kCVPixelBufferWidthKey] = @(output_width);
    attributes[(id)kCVPixelBufferHeightKey] = @(output_height);
    if (!attributes[(id)kCVPixelBufferPixelFormatTypeKey]) {
      attributes[(id)kCVPixelBufferPixelFormatTypeKey] = @(format);
    }
    if (!attributes[(id)kCVPixelBufferIOSurfacePropertiesKey]) {
      attributes[(id)kCVPixelBufferIOSurfacePropertiesKey] = @{};
    }
    CVReturn result = CVPixelBufferPoolCreate(
        kCFAllocatorDefault, NULL, (__bridge CFDictionaryRef)attributes,
        &pool);
    if (result != kCVReturnSuccess) {
      pool = nullptr;
      [new_processor endSession];
      reason = "mémoire insuffisante (" + std::to_string(result) + ")";
      return;
    }

    processor = new_processor;
    factor = chosen;
    active = true;
    SB_LOG(INFO) << "TizenTube upscale: " << Size(width, height) << " -> "
                 << Size(output_width, output_height) << " (x" << chosen
                 << ", " << FourCc(format) << ")";
  }

  // Updates the speed measurements; false when upscaling can't keep up.
  bool MeasureSpeed(double elapsed_ms, CMTime time) {
    frames++;
    average_ms = frames == 1 ? elapsed_ms : average_ms * 0.95 + elapsed_ms * 0.05;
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
    std::string status = Size(source_width, source_height) + " → " +
                         Size(output_width, output_height) + " (x" +
                         Decimal(factor);
    if (frames > 0) {
      status += ", " + Decimal(average_ms) + " ms/image";
    }
    return status + ")";
  }
};

VideoUpscaler::VideoUpscaler() : state_(new State) {
  RefreshScreenHeight();
}

VideoUpscaler::~VideoUpscaler() = default;

bool VideoUpscaler::WillUpscale(CVPixelBufferRef source) {
  State& s = *state_;
  if (!IsVideoUpscaleEnabled()) {
    // The scaler stays ready in case the setting is switched back on.
    s.Report("désactivé (SetVideoUpscale)");
    return false;
  }
  if (!source) {
    return false;
  }
  const int width = static_cast<int>(CVPixelBufferGetWidth(source));
  const int height = static_cast<int>(CVPixelBufferGetHeight(source));
  const OSType format = CVPixelBufferGetPixelFormatType(source);
  if (width != s.source_width || height != s.source_height ||
      format != s.source_format || g_screen_height.load() != s.screen_height) {
    s.Configure(width, height, format);
  }
  if (!s.active) {
    s.Report(s.reason);
    return false;
  }
  return true;
}

CVPixelBufferRef VideoUpscaler::Upscale(CVPixelBufferRef source,
                                        CMTime presentation_time) {
  State& s = *state_;
  if (!WillUpscale(source)) {
    return nullptr;
  }

  CVPixelBufferRef destination = nullptr;
  CVReturn result = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault,
                                                       s.pool, &destination);
  if (result != kCVReturnSuccess || !destination) {
    // Out of buffers for a moment: show this frame as it is.
    return nullptr;
  }

  const int64_t start_ns = TizenTubeDebugStats::MonotonicNowNs();
  bool processed = false;
  NSError* error = nil;
  @autoreleasepool {
    id source_frame = [(id<TTCVTFrameProcessorFrame>)[
        NSClassFromString(@"VTFrameProcessorFrame") alloc]
               initWithBuffer:source
        presentationTimeStamp:presentation_time];
    id destination_frame = [(id<TTCVTFrameProcessorFrame>)[
        NSClassFromString(@"VTFrameProcessorFrame") alloc]
               initWithBuffer:destination
        presentationTimeStamp:presentation_time];
    id parameters =
        source_frame && destination_frame
            ? [(id<TTCVTLowLatencySuperResolutionScalerParameters>)[
                  NSClassFromString(
                      @"VTLowLatencySuperResolutionScalerParameters") alloc]
                  initWithSourceFrame:source_frame
                     destinationFrame:destination_frame]
            : nil;
    processed = parameters &&
                [s.processor processWithParameters:parameters error:&error];
  }
  const double elapsed_ms =
      (TizenTubeDebugStats::MonotonicNowNs() - start_ns) / 1e6;

  if (!processed) {
    CVPixelBufferRelease(destination);
    s.Stop("erreur (" + Describe(error) + ")");
    s.Report(s.reason);
    return nullptr;
  }
  // Color space, transfer function and HDR metadata of the source.
  CVBufferPropagateAttachments(source, destination);

  if (!s.MeasureSpeed(elapsed_ms, presentation_time)) {
    const std::string why = "arrêté, trop lent (" + Decimal(s.average_ms) +
                            " ms/image pour " +
                            Decimal(s.frame_interval_ms) + " ms entre images)";
    s.Stop(why);
    s.Report(s.reason);
    // This frame is done: show it.
    return destination;
  }
  if (s.frames == 1 || s.frames % kStatusRefreshFrames == 0) {
    s.Report(s.ActiveStatus());
  }
  return destination;
}

}  // namespace starboard
