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

#import "starboard/tvos/shared/media/vp9_hw_av_video_sample_buffer_builder.h"

#include <algorithm>
#include <cstdlib>
#include <string>

#include "starboard/common/log.h"
#include "starboard/tvos/shared/media/vp9_av_sample_buffer_helper.h"

namespace starboard {

namespace {

const CMVideoCodecType kCodecTypeVP9 = 'vp09';

// The decoder is ~3x faster than real time for 4K60 HDR on an Apple TV 4K
// (3rd generation), so a small preroll is enough.
const size_t kPrerollFrameCount = 8;
const size_t kMaxNumberOfCachedFrames = 24;
// Same budget as the software decoder: decoded frames live in IOSurfaces.
const size_t kMaxMemoryBudget = 1.4 * 1024 * 1024 * 1024;

// Fields of a "vp09.PP.LL.DD..." codec string, -1 when missing.
struct Vp9CodecString {
  int profile = -1;
  int level = -1;
  int bit_depth = -1;
};

Vp9CodecString ParseVp9CodecString(const std::string& mime) {
  Vp9CodecString result;
  size_t pos = mime.find("vp09.");
  if (pos == std::string::npos) {
    return result;
  }
  const char* p = mime.c_str() + pos + 5;
  int* fields[] = {&result.profile, &result.level, &result.bit_depth};
  for (int* field : fields) {
    char* end = nullptr;
    long value = std::strtol(p, &end, 10);
    if (end == p) {
      break;
    }
    *field = static_cast<int>(value);
    if (*end != '.') {
      break;
    }
    p = end + 1;
  }
  return result;
}

int ValueOr(int value, int fallback) {
  return value > 0 ? value : fallback;
}

// Builds the VP Codec Configuration Box ("vpcC", version 1) VideoToolbox
// needs to create a VP9 decoder.
CFDataRef CreateVpcCBox(const VideoStreamInfo& stream_info, bool is_hdr) {
  const SbMediaColorMetadata& color = stream_info.color_metadata;
  Vp9CodecString codec = ParseVp9CodecString(stream_info.mime);
  int profile = codec.profile >= 0 ? codec.profile : (is_hdr ? 2 : 0);
  int level = ValueOr(codec.level, 51);
  int bit_depth = ValueOr(static_cast<int>(color.bits_per_channel),
                          ValueOr(codec.bit_depth, is_hdr ? 10 : 8));
  const int kChroma420Colocated = 1;
  int full_range = color.range == kSbMediaRangeIdFull ? 1 : 0;
  // SbMedia{Primary,Transfer,Matrix}Id use the ISO/IEC 23001-8 code points,
  // like vpcC.
  int primaries = ValueOr(static_cast<int>(color.primaries), is_hdr ? 9 : 1);
  int transfer = ValueOr(static_cast<int>(color.transfer), is_hdr ? 16 : 1);
  int matrix = ValueOr(static_cast<int>(color.matrix), is_hdr ? 9 : 1);

  const uint8_t box[] = {
      1,  // version
      0,
      0,
      0,  // flags
      static_cast<uint8_t>(profile),
      static_cast<uint8_t>(level),
      static_cast<uint8_t>((bit_depth << 4) | (kChroma420Colocated << 1) |
                           full_range),
      static_cast<uint8_t>(primaries),
      static_cast<uint8_t>(transfer),
      static_cast<uint8_t>(matrix),
      0,
      0,  // codecInitializationDataSize
  };
  return CFDataCreate(kCFAllocatorDefault, box, sizeof(box));
}

size_t ComputeMaxNumberOfCachedFrames(const VideoStreamInfo& stream_info,
                                      bool is_hdr) {
  size_t width = std::max(stream_info.frame_size.width, 1);
  size_t height = std::max(stream_info.frame_size.height, 1);
  size_t frame_size_in_bytes = width * height * (is_hdr ? 3 : 1.5);
  size_t frames = kMaxMemoryBudget / std::max<size_t>(frame_size_in_bytes, 1);
  return std::clamp<size_t>(frames, kPrerollFrameCount,
                            kMaxNumberOfCachedFrames);
}

}  // namespace

Vp9HwAVVideoSampleBufferBuilder::Vp9HwAVVideoSampleBufferBuilder(
    const VideoStreamInfo& video_stream_info)
    : is_hdr_(IsVp9HdrVideo(video_stream_info)),
      max_number_of_cached_frames_(
          ComputeMaxNumberOfCachedFrames(video_stream_info,
                                         IsVp9HdrVideo(video_stream_info))),
      preroll_frame_count_(kPrerollFrameCount) {
  if (is_hdr_) {
    pixel_buffer_attachments_ =
        CreateVp9HdrPixelBufferAttachments(video_stream_info.color_metadata);
  }
  SB_LOG(INFO) << "TizenTube: hardware VP9 decoder for "
               << video_stream_info.mime << (is_hdr_ ? " (HDR)" : " (SDR)");
}

Vp9HwAVVideoSampleBufferBuilder::~Vp9HwAVVideoSampleBufferBuilder() {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  Reset();
  if (pixel_buffer_attachments_) {
    CFRelease(pixel_buffer_attachments_);
    pixel_buffer_attachments_ = nullptr;
  }
}

void Vp9HwAVVideoSampleBufferBuilder::Reset() {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  AVVideoSampleBufferBuilder::Reset();
  {
    std::lock_guard lock(pending_input_buffers_mutex_);
    while (!pending_input_buffers_.empty()) {
      pending_input_buffers_.pop();
    }
  }
  if (decoder_thread_) {
    decoder_thread_->ScheduleAndWait(
        std::bind(&Vp9HwAVVideoSampleBufferBuilder::TeardownSession, this));
    decoder_thread_->Stop();
    decoder_thread_.reset();
  }
  stream_ended_ = false;
}

void Vp9HwAVVideoSampleBufferBuilder::WriteInputBuffer(
    const scoped_refptr<InputBuffer>& input_buffer,
    int64_t media_time_offset) {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  SB_DCHECK(input_buffer);
  SB_DCHECK(output_cb_);
  SB_DCHECK(input_buffer->video_stream_info().codec == kSbMediaVideoCodecVp9);

  if (error_occurred_) {
    SB_LOG(ERROR) << "WriteInputBuffer() was called after an error.";
    return;
  }
  if (stream_ended_) {
    ReportError("WriteInputBuffer() was called after WriteEndOfStream().");
    return;
  }
  if (!decoder_thread_) {
    // |media_time_offset| only changes after Reset().
    media_time_offset_ = media_time_offset;
    decoder_thread_ = JobThread::Create("vp9_hw_decoder");
  }
  SB_DCHECK(media_time_offset_ == media_time_offset);

  {
    std::lock_guard lock(pending_input_buffers_mutex_);
    pending_input_buffers_.push(input_buffer);
  }
  decoder_thread_->Schedule(
      std::bind(&Vp9HwAVVideoSampleBufferBuilder::DecodeOneBuffer, this));
}

void Vp9HwAVVideoSampleBufferBuilder::WriteEndOfStream() {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  if (error_occurred_) {
    SB_LOG(ERROR) << "WriteEndOfStream() was called after an error.";
    return;
  }
  if (decoder_thread_) {
    decoder_thread_->Schedule(
        std::bind(&Vp9HwAVVideoSampleBufferBuilder::DecodeEndOfStream, this));
  }
  stream_ended_ = true;
}

size_t Vp9HwAVVideoSampleBufferBuilder::GetPrerollFrameCount() const {
  return std::min(preroll_frame_count_, max_number_of_cached_frames_);
}

size_t Vp9HwAVVideoSampleBufferBuilder::GetMaxNumberOfCachedFrames() const {
  return max_number_of_cached_frames_;
}

bool Vp9HwAVVideoSampleBufferBuilder::EnsureSession(
    const scoped_refptr<InputBuffer>& input_buffer) {
  SB_DCHECK(decoder_thread_->BelongsToCurrentThread());
  const VideoStreamInfo& stream_info = input_buffer->video_stream_info();
  const int width = std::max(0, stream_info.frame_size.width);
  const int height = std::max(0, stream_info.frame_size.height);
  if (session_ && width == session_width_ && height == session_height_) {
    return true;
  }
  TeardownSession();

  CFDataRef vpcc = CreateVpcCBox(stream_info, is_hdr_);
  NSDictionary* extensions = @{
    (id)kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms :
        @{@"vpcC" : (__bridge NSData*)vpcc},
  };
  OSStatus status = CMVideoFormatDescriptionCreate(
      kCFAllocatorDefault, kCodecTypeVP9, width, height,
      (__bridge CFDictionaryRef)extensions, &format_description_);
  CFRelease(vpcc);
  if (status != noErr) {
    format_description_ = nullptr;
    ReportOSError("CMVideoFormatDescriptionCreate(vp09)", status);
    return false;
  }

  // Value of kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder,
  // whose symbol is not available on every tvOS deployment target.
  NSDictionary* decoder_specification = @{
    @"EnableHardwareAcceleratedVideoDecoder" : @YES,
  };
  NSDictionary* image_buffer_attributes = @{
    (id)kCVPixelBufferPixelFormatTypeKey : @(
        is_hdr_ ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
                : kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange),
    (id)kCVPixelBufferIOSurfacePropertiesKey : @{},
  };
  status = VTDecompressionSessionCreate(
      kCFAllocatorDefault, format_description_,
      (__bridge CFDictionaryRef)decoder_specification,
      (__bridge CFDictionaryRef)image_buffer_attributes,
      /*outputCallback=*/NULL, &session_);
  if (status != noErr) {
    session_ = nullptr;
    ReportOSError("VTDecompressionSessionCreate(vp09)", status);
    return false;
  }
  VTSessionSetProperty(session_, kVTDecompressionPropertyKey_RealTime,
                       kCFBooleanTrue);
  session_width_ = width;
  session_height_ = height;
  SB_LOG(INFO) << "TizenTube: VP9 VideoToolbox session " << width << "x"
               << height;
  return true;
}

void Vp9HwAVVideoSampleBufferBuilder::TeardownSession() {
  SB_DCHECK(decoder_thread_->BelongsToCurrentThread());
  if (session_) {
    VTDecompressionSessionWaitForAsynchronousFrames(session_);
    VTDecompressionSessionInvalidate(session_);
    CFRelease(session_);
    session_ = nullptr;
  }
  if (format_description_) {
    CFRelease(format_description_);
    format_description_ = nullptr;
  }
  session_width_ = 0;
  session_height_ = 0;
}

void Vp9HwAVVideoSampleBufferBuilder::DecodeOneBuffer() {
  SB_DCHECK(decoder_thread_->BelongsToCurrentThread());
  if (error_occurred_) {
    return;
  }
  scoped_refptr<InputBuffer> input_buffer;
  {
    std::lock_guard lock(pending_input_buffers_mutex_);
    if (pending_input_buffers_.empty()) {
      // Only happens while resetting.
      return;
    }
    input_buffer = pending_input_buffers_.front();
    pending_input_buffers_.pop();
  }
  if (!EnsureSession(input_buffer)) {
    return;
  }

  const size_t size = input_buffer->size();
  CMBlockBufferRef block = nullptr;
  OSStatus status = CMBlockBufferCreateWithMemoryBlock(
      kCFAllocatorDefault, NULL, size, kCFAllocatorDefault, NULL, 0, size,
      kCMBlockBufferAssureMemoryNowFlag, &block);
  if (status != noErr) {
    ReportOSError("CMBlockBufferCreateWithMemoryBlock", status);
    return;
  }
  status = CMBlockBufferReplaceDataBytes(input_buffer->data(), block, 0, size);
  if (status != noErr) {
    CFRelease(block);
    ReportOSError("CMBlockBufferReplaceDataBytes", status);
    return;
  }
  CMSampleTimingInfo timing_info = {
      .duration = kCMTimeInvalid,
      .presentationTimeStamp = CMTimeMake(input_buffer->timestamp(), 1000000),
      .decodeTimeStamp = kCMTimeInvalid,
  };
  CMSampleBufferRef sample = nullptr;
  status = CMSampleBufferCreateReady(kCFAllocatorDefault, block,
                                     format_description_, 1, 1, &timing_info,
                                     1, &size, &sample);
  CFRelease(block);
  if (status != noErr) {
    ReportOSError("CMSampleBufferCreateReady", status);
    return;
  }

  // Without kVTDecodeFrame_EnableAsynchronousDecompression the handler runs
  // before VTDecompressionSessionDecodeFrameWithOutputHandler() returns, which
  // keeps the output in decoding order (VP9 has no frame reordering).
  scoped_refptr<InputBuffer> decoding_buffer = input_buffer;
  VTDecodeInfoFlags info_flags = 0;
  status = VTDecompressionSessionDecodeFrameWithOutputHandler(
      session_, sample, /*decodeFlags=*/0, &info_flags,
      ^(OSStatus decode_status, VTDecodeInfoFlags decode_info_flags,
        CVImageBufferRef image_buffer, CMTime presentation_time_stamp,
        CMTime presentation_duration) {
        OnFrameDecoded(decoding_buffer, decode_status, decode_info_flags,
                       image_buffer);
      });
  CFRelease(sample);
  if (status != noErr) {
    ReportOSError("VTDecompressionSessionDecodeFrame(vp09)", status);
  }
}

void Vp9HwAVVideoSampleBufferBuilder::DecodeEndOfStream() {
  SB_DCHECK(decoder_thread_->BelongsToCurrentThread());
  if (error_occurred_) {
    return;
  }
  {
    std::lock_guard lock(pending_input_buffers_mutex_);
    if (!pending_input_buffers_.empty()) {
      // Inputs queued before the end of stream are decoded first.
      decoder_thread_->Schedule(
          std::bind(&Vp9HwAVVideoSampleBufferBuilder::DecodeEndOfStream,
                    this),
          5000);
      return;
    }
  }
  if (session_) {
    VTDecompressionSessionWaitForAsynchronousFrames(session_);
  }
}

void Vp9HwAVVideoSampleBufferBuilder::OnFrameDecoded(
    const scoped_refptr<InputBuffer>& input_buffer,
    OSStatus status,
    VTDecodeInfoFlags info_flags,
    CVImageBufferRef image_buffer) {
  if (error_occurred_) {
    return;
  }
  if (status != noErr) {
    ReportOSError("VP9 hardware decoding", status);
    return;
  }
  if (!image_buffer) {
    // A frame that is not shown (e.g. an alt-ref frame outside a superframe)
    // or a frame dropped by the decoder.
    return;
  }
  if (pixel_buffer_attachments_) {
    CVBufferSetAttachments(image_buffer, pixel_buffer_attachments_,
                           kCVAttachmentMode_ShouldPropagate);
  }

  const CMTime presentation_time =
      CMTimeMake(input_buffer->timestamp() + media_time_offset_, 1000000);
  // "Nettoyage de l'image" (compression artifacts), then "Upscale vidéo":
  // each shows its copy instead of its input when it made one. The cleaned
  // frame keeps the decoder's format when the upscaler will take it, and
  // goes to 10 bits otherwise.
  if (!upscaler_) {
    upscaler_ = std::make_unique<VideoUpscaler>();
  }
  if (!artifact_filter_) {
    artifact_filter_ = std::make_unique<VideoArtifactFilter>();
  }
  const bool upscale = upscaler_->WillUpscale(image_buffer);
  CVPixelBufferRef cleaned = artifact_filter_->Process(
      image_buffer, presentation_time, /*allow_ten_bit=*/!upscale);
  CVImageBufferRef upscaler_input = cleaned ? cleaned : image_buffer;
  CVPixelBufferRef upscaled =
      upscale ? upscaler_->Upscale(upscaler_input, presentation_time)
              : nullptr;
  CVImageBufferRef output_buffer = upscaled ? upscaled : upscaler_input;

  CMVideoFormatDescriptionRef format_description = nullptr;
  OSStatus result = CMVideoFormatDescriptionCreateForImageBuffer(
      kCFAllocatorDefault, output_buffer, &format_description);
  if (result != noErr) {
    if (upscaled) {
      CVPixelBufferRelease(upscaled);
    }
    if (cleaned) {
      CVPixelBufferRelease(cleaned);
    }
    ReportOSError("CMVideoFormatDescriptionCreateForImageBuffer", result);
    return;
  }
  CMSampleTimingInfo timing_info = {
      .duration = kCMTimeInvalid,
      .presentationTimeStamp = presentation_time,
      .decodeTimeStamp = kCMTimeInvalid,
  };
  CMSampleBufferRef cm_sample_buffer = nullptr;
  result = CMSampleBufferCreateReadyWithImageBuffer(
      kCFAllocatorDefault, output_buffer, format_description, &timing_info,
      &cm_sample_buffer);
  CFRelease(format_description);
  // |cm_sample_buffer| holds its own reference.
  if (upscaled) {
    CVPixelBufferRelease(upscaled);
  }
  if (cleaned) {
    CVPixelBufferRelease(cleaned);
  }
  if (result != noErr) {
    ReportOSError("CMSampleBufferCreateReadyWithImageBuffer", result);
    return;
  }

  scoped_refptr<AVSampleBuffer> sample_buffer(
      new AVSampleBuffer(cm_sample_buffer, input_buffer));
  output_cb_(sample_buffer);
}

}  // namespace starboard
