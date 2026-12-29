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

#import "starboard/tvos/shared/media/av1_hw_av_video_sample_buffer_builder.h"

#include <algorithm>
#include <cstdlib>
#include <string>

#include "starboard/common/log.h"
#include "starboard/tvos/shared/media/vp9_av_sample_buffer_helper.h"

namespace starboard {

namespace {

// The hardware decoder is much faster than real time, so a small preroll is
// enough (same values as the hardware VP9 decoder).
const size_t kPrerollFrameCount = 8;
const size_t kMaxNumberOfCachedFrames = 24;
// Same budget as the VP9 decoders: decoded frames live in IOSurfaces.
const size_t kMaxMemoryBudget = 1.4 * 1024 * 1024 * 1024;

const int kObuSequenceHeader = 1;

// Fields of an "av01.P.LLT.DD.M.CCC..." codec string, -1 when missing.
struct Av1CodecString {
  int profile = -1;
  int level = -1;
  int tier = -1;
  int bit_depth = -1;
  int monochrome = -1;
  int chroma_subsampling_x = -1;
  int chroma_subsampling_y = -1;
  int chroma_sample_position = -1;
};

Av1CodecString ParseAv1CodecString(const std::string& mime) {
  Av1CodecString result;
  size_t pos = mime.find("av01.");
  if (pos == std::string::npos) {
    return result;
  }
  const char* p = mime.c_str() + pos + 5;
  char* end = nullptr;

  long value = std::strtol(p, &end, 10);
  if (end == p || *end != '.') {
    return result;
  }
  result.profile = static_cast<int>(value);
  p = end + 1;

  value = std::strtol(p, &end, 10);
  if (end == p || (*end != 'M' && *end != 'H')) {
    return result;
  }
  result.level = static_cast<int>(value);
  result.tier = *end == 'H' ? 1 : 0;
  p = end + 1;
  if (*p != '.') {
    return result;
  }
  p++;

  value = std::strtol(p, &end, 10);
  if (end == p) {
    return result;
  }
  result.bit_depth = static_cast<int>(value);
  if (*end != '.') {
    return result;
  }
  p = end + 1;

  value = std::strtol(p, &end, 10);
  if (end == p) {
    return result;
  }
  result.monochrome = static_cast<int>(value);
  if (*end != '.') {
    return result;
  }
  p = end + 1;

  // Three digits: subsampling_x, subsampling_y, chroma_sample_position.
  if (p[0] >= '0' && p[0] <= '1' && p[1] >= '0' && p[1] <= '1' && p[2] >= '0' &&
      p[2] <= '3') {
    result.chroma_subsampling_x = p[0] - '0';
    result.chroma_subsampling_y = p[1] - '0';
    result.chroma_sample_position = p[2] - '0';
  }
  return result;
}

int ValueOr(int value, int fallback) {
  return value >= 0 ? value : fallback;
}

// Reads an leb128() value (AV1 spec 4.10.5). Returns false if |data| ends
// before it does.
bool ReadLeb128(const uint8_t* data,
                size_t size,
                uint64_t* value,
                size_t* length) {
  *value = 0;
  for (size_t i = 0; i < 8 && i < size; ++i) {
    *value |= static_cast<uint64_t>(data[i] & 0x7f) << (i * 7);
    if (!(data[i] & 0x80)) {
      *length = i + 1;
      return true;
    }
  }
  return false;
}

void AppendLeb128(uint64_t value, std::vector<uint8_t>* out) {
  do {
    uint8_t byte = value & 0x7f;
    value >>= 7;
    if (value) {
      byte |= 0x80;
    }
    out->push_back(byte);
  } while (value);
}

// Returns the sequence header OBU of a temporal unit, with its size field
// (as av1C's configOBUs needs it), or an empty vector. Key frames carry one.
std::vector<uint8_t> FindSequenceHeaderObu(const uint8_t* data, size_t size) {
  size_t pos = 0;
  while (pos < size) {
    const uint8_t header = data[pos];
    const int type = (header >> 3) & 0x0f;
    const bool has_extension = header & 0x04;
    const bool has_size_field = header & 0x02;
    const size_t header_size = has_extension ? 2 : 1;
    if (header_size > size - pos) {
      break;
    }
    uint64_t payload_size = size - pos - header_size;
    size_t size_field_length = 0;
    if (has_size_field &&
        !ReadLeb128(data + pos + header_size, size - pos - header_size,
                    &payload_size, &size_field_length)) {
      break;
    }
    const size_t payload_start = pos + header_size + size_field_length;
    if (payload_size > size - payload_start) {
      break;
    }
    if (type == kObuSequenceHeader) {
      std::vector<uint8_t> obu(data + pos, data + pos + header_size);
      obu[0] |= 0x02;  // obu_has_size_field
      AppendLeb128(payload_size, &obu);
      obu.insert(obu.end(), data + payload_start,
                 data + payload_start + payload_size);
      return obu;
    }
    if (!has_size_field) {
      // The OBU without size field is the last one of the temporal unit.
      break;
    }
    pos = payload_start + payload_size;
  }
  return {};
}

// Builds the AV1 Codec Configuration Box ("av1C", AV1-ISOBMFF 2.3) that
// VideoToolbox needs to create an AV1 decoder. The fields come from the codec
// string, and the sequence header OBU goes to configOBUs.
CFDataRef CreateAv1CBox(const VideoStreamInfo& stream_info,
                        bool is_ten_bit,
                        const std::vector<uint8_t>& sequence_header) {
  Av1CodecString codec = ParseAv1CodecString(stream_info.mime);
  const int profile = ValueOr(codec.profile, 0);
  // 5.1 (13) covers 4K60.
  const int level = ValueOr(codec.level, 13);
  const int tier = ValueOr(codec.tier, 0);
  const int high_bitdepth = is_ten_bit ? 1 : 0;
  const int monochrome = ValueOr(codec.monochrome, 0);
  const int subsampling_x = ValueOr(codec.chroma_subsampling_x, 1);
  const int subsampling_y = ValueOr(codec.chroma_subsampling_y, 1);
  const int sample_position = ValueOr(codec.chroma_sample_position, 0);

  std::vector<uint8_t> box = {
      0x81,  // marker, version 1
      static_cast<uint8_t>((profile << 5) | (level & 0x1f)),
      static_cast<uint8_t>((tier << 7) | (high_bitdepth << 6) |
                           (/*twelve_bit=*/0 << 5) | (monochrome << 4) |
                           (subsampling_x << 3) | (subsampling_y << 2) |
                           sample_position),
      0,  // no initial_presentation_delay
  };
  box.insert(box.end(), sequence_header.begin(), sequence_header.end());
  return CFDataCreate(kCFAllocatorDefault, box.data(), box.size());
}

bool IsAv1HdrVideo(const VideoStreamInfo& stream_info) {
  const SbMediaColorMetadata& color = stream_info.color_metadata;
  return color.primaries == kSbMediaPrimaryIdBt2020 ||
         color.transfer == kSbMediaTransferIdSmpteSt2084 ||
         color.transfer == kSbMediaTransferIdAribStdB67;
}

bool IsAv1TenBitVideo(const VideoStreamInfo& stream_info) {
  if (IsAv1HdrVideo(stream_info) ||
      stream_info.color_metadata.bits_per_channel == 10) {
    return true;
  }
  return ParseAv1CodecString(stream_info.mime).bit_depth == 10;
}

size_t ComputeMaxNumberOfCachedFrames(const VideoStreamInfo& stream_info,
                                      bool is_ten_bit) {
  size_t width = std::max(stream_info.frame_size.width, 1);
  size_t height = std::max(stream_info.frame_size.height, 1);
  size_t frame_size_in_bytes = width * height * (is_ten_bit ? 3 : 1.5);
  size_t frames = kMaxMemoryBudget / std::max<size_t>(frame_size_in_bytes, 1);
  return std::clamp<size_t>(frames, kPrerollFrameCount,
                            kMaxNumberOfCachedFrames);
}

}  // namespace

Av1HwAVVideoSampleBufferBuilder::Av1HwAVVideoSampleBufferBuilder(
    const VideoStreamInfo& video_stream_info)
    : is_hdr_(IsAv1HdrVideo(video_stream_info)),
      is_ten_bit_(IsAv1TenBitVideo(video_stream_info)),
      max_number_of_cached_frames_(
          ComputeMaxNumberOfCachedFrames(video_stream_info,
                                         IsAv1TenBitVideo(video_stream_info))),
      preroll_frame_count_(kPrerollFrameCount) {
  if (is_hdr_) {
    pixel_buffer_attachments_ =
        CreateVp9HdrPixelBufferAttachments(video_stream_info.color_metadata);
  }
  SB_LOG(INFO) << "TizenTube: hardware AV1 decoder for "
               << video_stream_info.mime << (is_hdr_ ? " (HDR)" : " (SDR)");
}

Av1HwAVVideoSampleBufferBuilder::~Av1HwAVVideoSampleBufferBuilder() {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  Reset();
  if (pixel_buffer_attachments_) {
    CFRelease(pixel_buffer_attachments_);
    pixel_buffer_attachments_ = nullptr;
  }
}

void Av1HwAVVideoSampleBufferBuilder::Reset() {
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
        std::bind(&Av1HwAVVideoSampleBufferBuilder::TeardownSession, this));
    decoder_thread_->Stop();
    decoder_thread_.reset();
  }
  stream_ended_ = false;
}

void Av1HwAVVideoSampleBufferBuilder::WriteInputBuffer(
    const scoped_refptr<InputBuffer>& input_buffer,
    int64_t media_time_offset) {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  SB_DCHECK(input_buffer);
  SB_DCHECK(output_cb_);
  SB_DCHECK(input_buffer->video_stream_info().codec == kSbMediaVideoCodecAv1);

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
    decoder_thread_ = JobThread::Create("av1_hw_decoder");
  }
  SB_DCHECK(media_time_offset_ == media_time_offset);

  {
    std::lock_guard lock(pending_input_buffers_mutex_);
    pending_input_buffers_.push(input_buffer);
  }
  decoder_thread_->Schedule(
      std::bind(&Av1HwAVVideoSampleBufferBuilder::DecodeOneBuffer, this));
}

void Av1HwAVVideoSampleBufferBuilder::WriteEndOfStream() {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  if (error_occurred_) {
    SB_LOG(ERROR) << "WriteEndOfStream() was called after an error.";
    return;
  }
  if (decoder_thread_) {
    decoder_thread_->Schedule(
        std::bind(&Av1HwAVVideoSampleBufferBuilder::DecodeEndOfStream, this));
  }
  stream_ended_ = true;
}

size_t Av1HwAVVideoSampleBufferBuilder::GetPrerollFrameCount() const {
  return std::min(preroll_frame_count_, max_number_of_cached_frames_);
}

size_t Av1HwAVVideoSampleBufferBuilder::GetMaxNumberOfCachedFrames() const {
  return max_number_of_cached_frames_;
}

bool Av1HwAVVideoSampleBufferBuilder::EnsureSession(
    const scoped_refptr<InputBuffer>& input_buffer) {
  SB_DCHECK(decoder_thread_->BelongsToCurrentThread());
  std::vector<uint8_t> sequence_header =
      FindSequenceHeaderObu(input_buffer->data(), input_buffer->size());
  if (session_ &&
      (sequence_header.empty() || sequence_header == sequence_header_)) {
    return true;
  }
  TeardownSession();

  const VideoStreamInfo& stream_info = input_buffer->video_stream_info();
  const int width = std::max(0, stream_info.frame_size.width);
  const int height = std::max(0, stream_info.frame_size.height);
  if (sequence_header.empty()) {
    SB_LOG(WARNING) << "TizenTube: AV1 stream does not start with a sequence"
                       " header, making the decoder without it.";
  }

  CFDataRef av1c = CreateAv1CBox(stream_info, is_ten_bit_, sequence_header);
  NSDictionary* extensions = @{
    (id)kCMFormatDescriptionExtension_SampleDescriptionExtensionAtoms :
        @{@"av1C" : (__bridge NSData*)av1c},
  };
  OSStatus status = CMVideoFormatDescriptionCreate(
      kCFAllocatorDefault, kCMVideoCodecType_AV1, width, height,
      (__bridge CFDictionaryRef)extensions, &format_description_);
  CFRelease(av1c);
  if (status != noErr) {
    format_description_ = nullptr;
    ReportOSError("CMVideoFormatDescriptionCreate(av01)", status);
    return false;
  }

  // Value of
  // kVTVideoDecoderSpecification_EnableHardwareAcceleratedVideoDecoder, whose
  // symbol is not available on every tvOS deployment target.
  NSDictionary* decoder_specification = @{
    @"EnableHardwareAcceleratedVideoDecoder" : @YES,
  };
  NSDictionary* image_buffer_attributes = @{
    (id)kCVPixelBufferPixelFormatTypeKey :
        @(is_ten_bit_ ? kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange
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
    ReportOSError("VTDecompressionSessionCreate(av01)", status);
    return false;
  }
  VTSessionSetProperty(session_, kVTDecompressionPropertyKey_RealTime,
                       kCFBooleanTrue);
  sequence_header_ = std::move(sequence_header);
  SB_LOG(INFO) << "TizenTube: AV1 VideoToolbox session " << width << "x"
               << height;
  return true;
}

void Av1HwAVVideoSampleBufferBuilder::TeardownSession() {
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
  sequence_header_.clear();
}

void Av1HwAVVideoSampleBufferBuilder::DecodeOneBuffer() {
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
  status =
      CMSampleBufferCreateReady(kCFAllocatorDefault, block, format_description_,
                                1, 1, &timing_info, 1, &size, &sample);
  CFRelease(block);
  if (status != noErr) {
    ReportOSError("CMSampleBufferCreateReady", status);
    return;
  }

  // Without kVTDecodeFrame_EnableAsynchronousDecompression the handler runs
  // before VTDecompressionSessionDecodeFrameWithOutputHandler() returns. An
  // AV1 temporal unit shows at most one frame, so the output stays in
  // presentation order.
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
    ReportOSError("VTDecompressionSessionDecodeFrame(av01)", status);
  }
}

void Av1HwAVVideoSampleBufferBuilder::DecodeEndOfStream() {
  SB_DCHECK(decoder_thread_->BelongsToCurrentThread());
  if (error_occurred_) {
    return;
  }
  {
    std::lock_guard lock(pending_input_buffers_mutex_);
    if (!pending_input_buffers_.empty()) {
      // Inputs queued before the end of stream are decoded first.
      decoder_thread_->Schedule(
          std::bind(&Av1HwAVVideoSampleBufferBuilder::DecodeEndOfStream, this),
          5000);
      return;
    }
  }
  if (session_) {
    VTDecompressionSessionWaitForAsynchronousFrames(session_);
  }
}

void Av1HwAVVideoSampleBufferBuilder::OnFrameDecoded(
    const scoped_refptr<InputBuffer>& input_buffer,
    OSStatus status,
    VTDecodeInfoFlags info_flags,
    CVImageBufferRef image_buffer) {
  if (error_occurred_) {
    return;
  }
  if (status != noErr) {
    ReportOSError("AV1 hardware decoding", status);
    return;
  }
  if (!image_buffer) {
    // A temporal unit that shows no frame, or a frame dropped by the decoder.
    return;
  }
  if (pixel_buffer_attachments_) {
    CVBufferSetAttachments(image_buffer, pixel_buffer_attachments_,
                           kCVAttachmentMode_ShouldPropagate);
  }

  const CMTime presentation_time =
      CMTimeMake(input_buffer->timestamp() + media_time_offset_, 1000000);
  // "Picture cleanup" (compression artifacts), then "Video upscale":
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
      upscale ? upscaler_->Upscale(upscaler_input, presentation_time) : nullptr;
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
