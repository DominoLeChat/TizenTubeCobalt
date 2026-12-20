// Copyright 2020 The Cobalt Authors. All Rights Reserved.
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

#import "starboard/tvos/shared/media/av_audio_sample_buffer_builder.h"

#import <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "starboard/shared/starboard/player/decoded_audio_internal.h"
#include "starboard/shared/starboard/player/filter/audio_enhancer.h"
#include "starboard/shared/starboard/player/filter/tizentube_debug_stats.h"
#include "third_party/opus/src/include/opus.h"
#include "third_party/opus/src/include/opus_multistream.h"

namespace starboard {

namespace {

constexpr AudioFormatID kAudioFormatMPEG4QAAC =
    'qaac';  // 0x71, 0x61, 0x61, 0x63

constexpr int kAacFramesPerPacket = 1024;
constexpr int kADTSHeaderSize = 7;

// TizenTube debug overlay: where the sound goes (HDMI, AirPlay, Bluetooth
// headphones...), at which sample rate and with how many channels. A
// Bluetooth output re-encodes the audio (AAC for AirPods), whatever the
// quality of the stream.
void ReportAudioRoute() {
  @autoreleasepool {
    AVAudioSession* session = [AVAudioSession sharedInstance];
    NSMutableArray<NSString*>* outputs = [NSMutableArray array];
    for (AVAudioSessionPortDescription* port in session.currentRoute
             .outputs) {
      NSString* type = port.portType;
      NSString* kind = type;
      if ([type isEqualToString:AVAudioSessionPortHDMI]) {
        kind = @"HDMI";
      } else if ([type isEqualToString:AVAudioSessionPortAirPlay]) {
        kind = @"AirPlay";
      } else if ([type isEqualToString:AVAudioSessionPortBluetoothA2DP] ||
                 [type isEqualToString:AVAudioSessionPortBluetoothLE] ||
                 [type isEqualToString:AVAudioSessionPortBluetoothHFP]) {
        kind = @"Bluetooth";
      } else if ([type isEqualToString:AVAudioSessionPortUSBAudio]) {
        kind = @"USB";
      }
      [outputs addObject:[NSString stringWithFormat:@"%@ (%@)", kind,
                                                    port.portName ?: @"?"]];
    }
    NSString* text = [NSString
        stringWithFormat:@"%@ · %.0f Hz · %ld channels",
                         outputs.count ? [outputs componentsJoinedByString:@", "]
                                       : @"?",
                         session.sampleRate,
                         static_cast<long>(session.outputNumberOfChannels)];
    TizenTubeDebugStats::ReportAudioOutput(text.UTF8String ?: "");
  }
}

// TizenTube: runs the audio effects (EQ, harmonics, dynamics... shared with
// the Android version) on decoded float PCM, then wraps it into a sample
// buffer for AVSampleBufferAudioRenderer. Used by every builder that decodes
// before the renderer (Opus, and unencrypted stereo AAC).
class PcmEffects {
 public:
  PcmEffects(int channels, int sample_rate, const char* codec_name)
      : channels_(channels), sample_rate_(sample_rate) {
    enhancer_ = std::make_unique<AudioEnhancer>(channels, sample_rate);
    TizenTubeDebugStats::ReportAudioPath(
        "PCM (AVSampleBufferAudioRenderer)",
        std::to_string(channels) + " ch, " + std::to_string(sample_rate) +
            " Hz",
        codec_name);
    ReportAudioRoute();
  }

  void Reset() { enhancer_->Reset(); }

  // How much earlier the processed buffer must be played (its presentation
  // time moved back) to stay in sync with the picture: the effects' delay.
  int64_t LatencyUs() const {
    const int frames = enhancer_->latency_frames();
    if (frames != reported_latency_frames_) {
      reported_latency_frames_ = frames;
      TizenTubeDebugStats::ReportAudioLatencyCompensation(
          static_cast<int64_t>(frames) * 1000000 / sample_rate_);
    }
    return static_cast<int64_t>(frames) * 1000000 / sample_rate_;
  }

  void Process(float* pcm, int frames) {
    if (frames <= 0) {
      return;
    }
    const int samples = frames * channels_;
    const bool measure = TizenTubeDebugStats::IsEnabled();
    float peak_in = 0;
    int64_t start_ns = 0;
    if (measure) {
      // Bandwidth of the decoded stream, before the effects can add treble.
      TizenTubeDebugStats::AnalyzeAudio(false, pcm, frames, channels_,
                                        sample_rate_);
      peak_in = TizenTubeDebugStats::Peak(pcm, samples);
      start_ns = TizenTubeDebugStats::MonotonicNowNs();
    }
    enhancer_->Process(pcm, frames, GetAudioEnhancerSettings());
    int limited_frames = 0;
    float limiter_min_gain = 1.f;
    enhancer_->TakeLimiterStats(&limited_frames, &limiter_min_gain);
    if (measure) {
      TizenTubeDebugStats::ReportAudioProcessing(
          peak_in, TizenTubeDebugStats::Peak(pcm, samples),
          TizenTubeDebugStats::MonotonicNowNs() - start_ns, frames,
          sample_rate_, limited_frames, limiter_min_gain);
      TizenTubeDebugStats::AnalyzeAudio(true, pcm, frames, channels_,
                                        sample_rate_);
    }
  }

 private:
  const int channels_;
  const int sample_rate_;
  std::unique_ptr<AudioEnhancer> enhancer_;
  mutable int reported_latency_frames_ = -1;
};

// Float PCM, interleaved, as decoded by libopus and AudioConverter.
AudioStreamBasicDescription FloatPcmFormat(int channels, int sample_rate) {
  AudioStreamBasicDescription format = {0};
  format.mSampleRate = sample_rate;
  format.mFormatID = kAudioFormatLinearPCM;
  format.mFormatFlags = kAudioFormatFlagIsFloat;
  format.mBitsPerChannel =
      8 * GetBytesPerSample(kSbMediaAudioSampleTypeFloat32);
  format.mChannelsPerFrame = channels;
  format.mBytesPerFrame =
      channels * GetBytesPerSample(kSbMediaAudioSampleTypeFloat32);
  format.mFramesPerPacket = 1;
  format.mBytesPerPacket = format.mBytesPerFrame;
  return format;
}

// Copies |bytes| of PCM into a new sample buffer of |frames| frames.
OSStatus CreatePcmSampleBuffer(CMAudioFormatDescriptionRef format_description,
                               const void* data,
                               size_t bytes,
                               int frames,
                               int64_t timestamp_us,
                               CMSampleBufferRef* sample_buffer,
                               const char** failed_action) {
  CMBlockBufferRef block;
  OSStatus status = CMBlockBufferCreateWithMemoryBlock(
      NULL, NULL, bytes, NULL, NULL, 0, bytes, 0, &block);
  if (status != 0) {
    *failed_action = "BlockBufferCreate";
    return status;
  }
  status = CMBlockBufferReplaceDataBytes(data, block, 0, bytes);
  if (status != 0) {
    *failed_action = "BlockCopyData";
    CFRelease(block);
    return status;
  }
  status = CMAudioSampleBufferCreateWithPacketDescriptions(
      NULL, block, true, NULL, NULL, format_description, frames,
      CMTimeMake(timestamp_us, 1000000), NULL, sample_buffer);
  CFRelease(block);
  if (status != 0) {
    *failed_action = "CreateSampleBuffer";
  }
  return status;
}

class AacAVSampleBufferBuilder : public AVAudioSampleBufferBuilder {
 public:
  AacAVSampleBufferBuilder(const AudioStreamInfo& audio_stream_info,
                           bool is_encrypted)
      : AVAudioSampleBufferBuilder(audio_stream_info) {
    // TizenTube: unencrypted mono/stereo AAC (YouTube's itag 140, used when a
    // video has no Opus track) is decoded here so the audio effects apply to
    // it too. Encrypted (FairPlay) and multichannel AAC stay compressed.
    if (!is_encrypted && audio_stream_info.number_of_channels >= 1 &&
        audio_stream_info.number_of_channels <= 2 && CreateDecoder()) {
      return;
    }
    TizenTubeDebugStats::ReportAudioPath(
        std::string("compressed → AVSampleBufferAudioRenderer") +
            (is_encrypted ? " (encrypted)" : ""),
        std::to_string(audio_stream_info.number_of_channels) + " ch, " +
            std::to_string(audio_stream_info.samples_per_second) + " Hz",
        "aac");
    ReportAacProfile(audio_stream_info);
    ReportAudioRoute();
    AudioStreamBasicDescription input_format = {0};
    input_format.mSampleRate = audio_stream_info.samples_per_second;
    input_format.mFormatID =
        is_encrypted ? kAudioFormatMPEG4QAAC : kAudioFormatMPEG4AAC;
    input_format.mFormatFlags = kAudioFormatFlagIsFloat;
    input_format.mBitsPerChannel = 0;
    input_format.mChannelsPerFrame = audio_stream_info.number_of_channels;
    input_format.mBytesPerFrame = 0;
    input_format.mFramesPerPacket = kAacFramesPerPacket;
    input_format.mBytesPerPacket = 0;

    OSStatus status = CMAudioFormatDescriptionCreate(
        kCFAllocatorDefault, &input_format, 0, NULL, 0, NULL, NULL,
        &format_description_);
    if (status != 0) {
      RecordOSError("CreateAudioFormatDescription", status);
    }
  }

  ~AacAVSampleBufferBuilder() override {
    if (converter_) {
      AudioConverterDispose(converter_);
    }
    if (format_description_) {
      CFRelease(format_description_);
    }
  }

  void Reset() override {
    AVAudioSampleBufferBuilder::Reset();
    if (converter_) {
      AudioConverterReset(converter_);
    }
    if (effects_) {
      effects_->Reset();
    }
  }

  bool BuildSampleBuffer(const scoped_refptr<InputBuffer>& input_buffer,
                         int64_t media_time_offset,
                         CMSampleBufferRef* sample_buffer,
                         size_t* frames_in_buffer) override {
    SB_DCHECK(thread_checker_.CalledOnValidThread());
    SB_DCHECK(input_buffer);
    SB_DCHECK(sample_buffer);
    SB_DCHECK(frames_in_buffer);
    SB_DCHECK(!error_occurred_);
    SB_DCHECK(input_buffer->audio_stream_info().codec == kSbMediaAudioCodecAac);

    if (converter_) {
      return BuildDecodedSampleBuffer(input_buffer, media_time_offset,
                                      sample_buffer, frames_in_buffer);
    }

    if (TizenTubeDebugStats::IsEnabled()) {
      TizenTubeDebugStats::ReportEncodedAudio(
          input_buffer->size() - kADTSHeaderSize, input_buffer->timestamp());
    }
    CMBlockBufferRef block;
    // TODO: Avoid releasing |input_buffer| before |sample_buffer| is released,
    // the internal data may be still in use.
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(
        NULL, const_cast<uint8_t*>(input_buffer->data() + kADTSHeaderSize),
        input_buffer->size() - kADTSHeaderSize, kCFAllocatorNull, NULL, 0,
        input_buffer->size() - kADTSHeaderSize, 0, &block);
    if (status != 0) {
      RecordOSError("CreateBlockBuffer", status);
      return false;
    }

    AudioStreamPacketDescription packet_desc = {0};
    packet_desc.mDataByteSize = input_buffer->size() - kADTSHeaderSize;
    packet_desc.mStartOffset = 0;
    packet_desc.mVariableFramesInPacket = kAacFramesPerPacket;

    status = CMAudioSampleBufferCreateWithPacketDescriptions(
        NULL, block, true, NULL, NULL, format_description_, 1,
        CMTimeMake(input_buffer->timestamp() + media_time_offset, 1000000),
        &packet_desc, sample_buffer);
    CFRelease(block);
    if (status != 0) {
      RecordOSError("CreateSampleBuffer", status);
      return false;
    }
    *frames_in_buffer = kAacFramesPerPacket;
    return true;
  }

 private:
  // AAC-LC (YouTube's itag 140) or HE-AAC (itag 139, ~48 kb/s, its treble
  // rebuilt by SBR), from the stream's AudioSpecificConfig.
  static void ReportAacProfile(const AudioStreamInfo& audio_stream_info) {
    std::string profile = TizenTubeDebugStats::DescribeAacConfig(
        audio_stream_info.audio_specific_config);
    TizenTubeDebugStats::ReportAudioCodecDetail(profile.empty() ? "AAC"
                                                                : profile);
  }

  struct InputPacket {
    const uint8_t* data = nullptr;
    UInt32 size = 0;
    AudioStreamPacketDescription description = {0};
    bool used = false;
  };

  static OSStatus ProvideInput(AudioConverterRef converter,
                               UInt32* packets,
                               AudioBufferList* data,
                               AudioStreamPacketDescription** description,
                               void* user_data) {
    InputPacket* input = static_cast<InputPacket*>(user_data);
    if (input->used) {
      *packets = 0;
      return 0;
    }
    *packets = 1;
    data->mNumberBuffers = 1;
    data->mBuffers[0].mData = const_cast<uint8_t*>(input->data);
    data->mBuffers[0].mDataByteSize = input->size;
    if (description) {
      *description = &input->description;
    }
    input->used = true;
    return 0;
  }

  // Same AAC to float PCM conversion as TvosAudioDecoder. Returns false (and
  // leaves the builder on the compressed path) if it cannot be set up.
  bool CreateDecoder() {
    const int channels = audio_stream_info_.number_of_channels;
    const int rate = audio_stream_info_.samples_per_second;
    AudioStreamBasicDescription input_format = {0};
    input_format.mSampleRate = rate;
    input_format.mFormatID = kAudioFormatMPEG4AAC;
    input_format.mFormatFlags = kAudioFormatFlagIsFloat;
    input_format.mChannelsPerFrame = channels;
    input_format.mFramesPerPacket = kAacFramesPerPacket;
    AudioStreamBasicDescription output_format = FloatPcmFormat(channels, rate);

    OSStatus status =
        AudioConverterNew(&input_format, &output_format, &converter_);
    if (status != 0) {
      SB_LOG(WARNING) << "AAC decoder unavailable (" << status
                      << "), audio effects are off for AAC.";
      converter_ = nullptr;
      return false;
    }
    AudioChannelLayout channel_layout = {0};
    channel_layout.mChannelLayoutTag = channels == 1
                                           ? kAudioChannelLayoutTag_Mono
                                           : kAudioChannelLayoutTag_Stereo;
    status = CMAudioFormatDescriptionCreate(
        NULL, &output_format, sizeof(channel_layout), &channel_layout, 0, NULL,
        NULL, &format_description_);
    if (status != 0) {
      SB_LOG(WARNING) << "PCM format description failed (" << status
                      << "), audio effects are off for AAC.";
      AudioConverterDispose(converter_);
      converter_ = nullptr;
      format_description_ = nullptr;
      return false;
    }
    effects_ = std::make_unique<PcmEffects>(channels, rate, "aac");
    ReportAacProfile(audio_stream_info_);
    pcm_.resize(kAacFramesPerPacket * channels);
    return true;
  }

  bool BuildDecodedSampleBuffer(const scoped_refptr<InputBuffer>& input_buffer,
                                int64_t media_time_offset,
                                CMSampleBufferRef* sample_buffer,
                                size_t* frames_in_buffer) {
    const int channels = audio_stream_info_.number_of_channels;
    const int64_t timestamp = input_buffer->timestamp() + media_time_offset;
    if (input_buffer->size() <= kADTSHeaderSize) {
      return WrapPcm(0, timestamp - effects_->LatencyUs(), sample_buffer,
                     frames_in_buffer);
    }
    InputPacket input;
    input.data = input_buffer->data() + kADTSHeaderSize;
    input.size = input_buffer->size() - kADTSHeaderSize;
    input.description.mDataByteSize = input.size;
    if (TizenTubeDebugStats::IsEnabled()) {
      TizenTubeDebugStats::ReportEncodedAudio(input.size,
                                              input_buffer->timestamp());
    }

    AudioBufferList output;
    output.mNumberBuffers = 1;
    output.mBuffers[0].mNumberChannels = channels;
    output.mBuffers[0].mData = pcm_.data();
    output.mBuffers[0].mDataByteSize =
        static_cast<UInt32>(pcm_.size() * sizeof(float));
    UInt32 frames = kAacFramesPerPacket;
    OSStatus status = AudioConverterFillComplexBuffer(
        converter_, ProvideInput, &input, &frames, &output, NULL);
    if (status != 0) {
      RecordOSError("DecodeAac", status);
      return false;
    }
    effects_->Process(pcm_.data(), frames);
    return WrapPcm(frames, timestamp - effects_->LatencyUs(), sample_buffer,
                   frames_in_buffer);
  }

  // Wraps the first |frames| frames of |pcm_|. With no frame (empty packet or
  // decoder priming), one packet of silence keeps the timeline continuous.
  bool WrapPcm(UInt32 frames,
               int64_t timestamp,
               CMSampleBufferRef* sample_buffer,
               size_t* frames_in_buffer) {
    const int channels = audio_stream_info_.number_of_channels;
    if (frames == 0) {
      frames = kAacFramesPerPacket;
      std::fill(pcm_.begin(), pcm_.end(), 0.f);
    }
    const char* failed_action = nullptr;
    OSStatus status = CreatePcmSampleBuffer(
        format_description_, pcm_.data(), frames * channels * sizeof(float),
        frames, timestamp, sample_buffer, &failed_action);
    if (status != 0) {
      RecordOSError(failed_action, status);
      return false;
    }
    *frames_in_buffer = frames;
    return true;
  }

  CMAudioFormatDescriptionRef format_description_ = nullptr;
  // Set when the AAC is decoded here (effects on), null on the compressed
  // path.
  AudioConverterRef converter_ = nullptr;
  std::unique_ptr<PcmEffects> effects_;
  std::vector<float> pcm_;
};

typedef struct {
  int nb_streams;
  int nb_coupled_streams;
  unsigned char mapping[8];
} VorbisLayout;

/* Index is nb_channel-1 */
static const VorbisLayout vorbis_mappings[8] = {
    {1, 0, {0}},                      /* 1: mono */
    {1, 1, {0, 1}},                   /* 2: stereo */
    {2, 1, {0, 2, 1}},                /* 3: 1-d surround */
    {2, 2, {0, 1, 2, 3}},             /* 4: quadraphonic surround */
    {3, 2, {0, 4, 1, 2, 3}},          /* 5: 5-channel surround */
    {4, 2, {0, 4, 1, 2, 3, 5}},       /* 6: 5.1 surround */
    {4, 3, {0, 4, 1, 2, 3, 5, 6}},    /* 7: 6.1 surround */
    {5, 3, {0, 6, 1, 2, 3, 4, 5, 7}}, /* 8: 7.1 surround */
};

class OpusAVSampleBufferBuilder : public AVAudioSampleBufferBuilder {
 public:
  explicit OpusAVSampleBufferBuilder(const AudioStreamInfo& audio_stream_info)
      : AVAudioSampleBufferBuilder(audio_stream_info) {
    AudioStreamBasicDescription input_format =
        FloatPcmFormat(audio_stream_info_.number_of_channels,
                       audio_stream_info_.samples_per_second);

    AudioChannelLayout channel_layout = {0};
    channel_layout.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;

    OSStatus status = CMAudioFormatDescriptionCreate(
        NULL, &input_format, sizeof(channel_layout), &channel_layout, 0, NULL,
        NULL, &format_description_);
    if (status != 0) {
      RecordOSError("CreateAudioFormatDescription", status);
    }

    const VorbisLayout& layout =
        vorbis_mappings[audio_stream_info_.number_of_channels - 1];
    int error;
    opus_decoder_ = opus_multistream_decoder_create(
        audio_stream_info_.samples_per_second,
        audio_stream_info_.number_of_channels, layout.nb_streams,
        layout.nb_coupled_streams, layout.mapping, &error);
    if (error != OPUS_OK) {
      RecordError("Failed to create decoder");
    }
    // TizenTube: Opus is decoded here to PCM before AVSampleBufferAudioRenderer,
    // so this is where the audio effects (EQ, harmonics, dynamics...) of the
    // Android version can run on Apple TV.
    effects_ = std::make_unique<PcmEffects>(
        audio_stream_info_.number_of_channels,
        audio_stream_info_.samples_per_second, "opus");
  }

  void Reset() override {
    AVAudioSampleBufferBuilder::Reset();
    effects_->Reset();
    last_toc_ = -1;
  }

  ~OpusAVSampleBufferBuilder() override {
    if (opus_decoder_) {
      opus_multistream_decoder_destroy(opus_decoder_);
    }
    CFRelease(format_description_);
  }

  bool BuildSampleBuffer(const scoped_refptr<InputBuffer>& input_buffer,
                         int64_t media_time_offset,
                         CMSampleBufferRef* sample_buffer,
                         size_t* frames_in_buffer) override {
    SB_DCHECK(thread_checker_.CalledOnValidThread());
    SB_DCHECK(input_buffer);
    SB_DCHECK(sample_buffer);
    SB_DCHECK(frames_in_buffer);
    SB_DCHECK(!error_occurred_);
    SB_DCHECK(input_buffer->audio_stream_info().codec ==
              kSbMediaAudioCodecOpus);

    if (TizenTubeDebugStats::IsEnabled() && input_buffer->size() > 0) {
      // The real bitrate, and what the encoder chose for this packet (mode,
      // audio bandwidth, frame length), from its first (TOC) byte.
      TizenTubeDebugStats::ReportEncodedAudio(input_buffer->size(),
                                              input_buffer->timestamp());
      const int toc = input_buffer->data()[0] & ~0x3;
      if (toc != last_toc_) {
        last_toc_ = toc;
        TizenTubeDebugStats::ReportAudioCodecDetail(
            "Opus " +
            TizenTubeDebugStats::DescribeOpusToc(static_cast<uint8_t>(toc)));
      }
    }

    int frames_in_packet =
        opus_packet_get_nb_frames(input_buffer->data(), input_buffer->size());
    int samples_per_frame = opus_packet_get_samples_per_frame(
        input_buffer->data(), audio_stream_info_.samples_per_second);
    int frams_size = frames_in_packet * samples_per_frame;
    SB_DCHECK(frams_size > 0);

    DecodedAudio decoded_audio(
        audio_stream_info_.number_of_channels, kSbMediaAudioSampleTypeFloat32,
        input_buffer->timestamp() + media_time_offset,
        audio_stream_info_.number_of_channels * frams_size *
            GetBytesPerSample(kSbMediaAudioSampleTypeFloat32));
    int decoded_frames = opus_multistream_decode_float(
        opus_decoder_, static_cast<const unsigned char*>(input_buffer->data()),
        input_buffer->size(), reinterpret_cast<float*>(decoded_audio.data()),
        frams_size, 0);

    SB_DCHECK(decoded_frames == frams_size);

    effects_->Process(reinterpret_cast<float*>(decoded_audio.data()),
                      decoded_frames);

    const char* failed_action = nullptr;
    // Played earlier by the effects' delay, so that it stays on the picture.
    OSStatus status = CreatePcmSampleBuffer(
        format_description_, decoded_audio.data(),
        decoded_audio.size_in_bytes(), decoded_frames,
        input_buffer->timestamp() + media_time_offset -
            effects_->LatencyUs(),
        sample_buffer, &failed_action);
    if (status != 0) {
      RecordOSError(failed_action, status);
      return false;
    }
    *frames_in_buffer = decoded_frames;
    return true;
  }

 private:
  CMAudioFormatDescriptionRef format_description_ = {0};
  OpusMSDecoder* opus_decoder_ = nullptr;
  // TOC byte (without its frame count code) of the last packet described in
  // the overlay.
  int last_toc_ = -1;
  std::unique_ptr<PcmEffects> effects_;
};

const int kAc3FramesPerPacket = 1536;

// TODO: Abstract AacAVSampleBufferBuilder and Ac3AVSampleBufferBuilder.
class Ac3AVSampleBufferBuilder : public AVAudioSampleBufferBuilder {
 public:
  explicit Ac3AVSampleBufferBuilder(const AudioStreamInfo& audio_stream_info)
      : AVAudioSampleBufferBuilder(audio_stream_info) {
    AudioStreamBasicDescription input_format = {0};
    if (audio_stream_info.codec == kSbMediaAudioCodecAc3) {
      input_format.mFormatID = kAudioFormatAC3;
    } else {
      SB_DCHECK(audio_stream_info.codec == kSbMediaAudioCodecEac3);
      input_format.mFormatID = kAudioFormatEnhancedAC3;
    }
    // TizenTube debug overlay: Dolby is played as is, without the effects.
    TizenTubeDebugStats::ReportAudioPath(
        "compressed → AVSampleBufferAudioRenderer (Dolby, no effects)",
        std::to_string(audio_stream_info.number_of_channels) + " ch, " +
            std::to_string(audio_stream_info.samples_per_second) + " Hz",
        audio_stream_info.codec == kSbMediaAudioCodecAc3 ? "ac3" : "eac3");
    ReportAudioRoute();
    input_format.mSampleRate = audio_stream_info_.samples_per_second;
    input_format.mFormatFlags = kAudioFormatFlagIsFloat;
    input_format.mBitsPerChannel = 0;
    input_format.mChannelsPerFrame = audio_stream_info_.number_of_channels;
    input_format.mBytesPerFrame = 0;
    input_format.mFramesPerPacket = kAc3FramesPerPacket;
    input_format.mBytesPerPacket = 0;

    OSStatus status;

    if (audio_stream_info_.number_of_channels == 6) {
      AudioChannelLayout channel_layout = {0};
      channel_layout.mChannelLayoutTag = kAudioChannelLayoutTag_EAC_6_0_A;

      status = CMAudioFormatDescriptionCreate(
          kCFAllocatorDefault, &input_format, sizeof(channel_layout),
          &channel_layout, 0, NULL, NULL, &format_description_);
    } else {
      status = CMAudioFormatDescriptionCreate(kCFAllocatorDefault,
                                              &input_format, 0, NULL, 0, NULL,
                                              NULL, &format_description_);
    }
    if (status != 0) {
      RecordOSError("CreateAudioFormatDescription", status);
    }
  }

  ~Ac3AVSampleBufferBuilder() override { CFRelease(format_description_); }

  bool BuildSampleBuffer(const scoped_refptr<InputBuffer>& input_buffer,
                         int64_t media_time_offset,
                         CMSampleBufferRef* sample_buffer,
                         size_t* frames_in_buffer) override {
    SB_DCHECK(thread_checker_.CalledOnValidThread());
    SB_DCHECK(input_buffer);
    SB_DCHECK(sample_buffer);
    SB_DCHECK(frames_in_buffer);
    SB_DCHECK(!error_occurred_);
    SB_DCHECK(input_buffer->audio_stream_info().codec ==
              audio_stream_info_.codec);

    if (TizenTubeDebugStats::IsEnabled()) {
      TizenTubeDebugStats::ReportEncodedAudio(input_buffer->size(),
                                              input_buffer->timestamp());
    }
    CMBlockBufferRef block;
    // TODO: Avoid releasing |input_buffer| before |sample_buffer| is released,
    // the internal data may be still in use.
    OSStatus status = CMBlockBufferCreateWithMemoryBlock(
        NULL, const_cast<uint8_t*>(input_buffer->data()), input_buffer->size(),
        kCFAllocatorNull, NULL, 0, input_buffer->size(), 0, &block);
    if (status != 0) {
      RecordOSError("CreateBlockBuffer", status);
      return false;
    }

    AudioStreamPacketDescription packet_desc = {0};
    packet_desc.mDataByteSize = input_buffer->size();
    packet_desc.mStartOffset = 0;
    packet_desc.mVariableFramesInPacket = kAc3FramesPerPacket;

    status = CMAudioSampleBufferCreateWithPacketDescriptions(
        NULL, block, true, NULL, NULL, format_description_, 1,
        CMTimeMake(input_buffer->timestamp() + media_time_offset, 1000000),
        &packet_desc, sample_buffer);
    CFRelease(block);
    if (status != 0) {
      RecordOSError("CreateSampleBuffer", status);
      return false;
    }
    *frames_in_buffer = kAc3FramesPerPacket;
    return true;
  }

 private:
  CMAudioFormatDescriptionRef format_description_ = {0};
};

}  // namespace

// static
AVAudioSampleBufferBuilder* AVAudioSampleBufferBuilder::CreateBuilder(
    const AudioStreamInfo& audio_stream_info,
    bool is_encrypted) {
  if (audio_stream_info.codec == kSbMediaAudioCodecAac) {
    return new AacAVSampleBufferBuilder(audio_stream_info, is_encrypted);
  }
  if (audio_stream_info.codec == kSbMediaAudioCodecOpus) {
    return new OpusAVSampleBufferBuilder(audio_stream_info);
  }
  if (audio_stream_info.codec == kSbMediaAudioCodecAc3 ||
      audio_stream_info.codec == kSbMediaAudioCodecEac3) {
    return new Ac3AVSampleBufferBuilder(audio_stream_info);
  }
  SB_NOTREACHED();
  return nullptr;
}

void AVAudioSampleBufferBuilder::Reset() {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  error_occurred_ = false;
}

bool AVAudioSampleBufferBuilder::BuildSilenceSampleBuffer(
    int64_t timestamp,
    CMSampleBufferRef* sample_buffer,
    size_t* frames_in_buffer) {
  size_t bytes_per_sample = GetBytesPerSample(kSbMediaAudioSampleTypeFloat32);
  size_t bytes_per_frame =
      bytes_per_sample * audio_stream_info_.number_of_channels;
  CMAudioFormatDescriptionRef format_description = {0};
  AudioStreamBasicDescription input_format = {0};
  input_format.mSampleRate = audio_stream_info_.samples_per_second;
  input_format.mFormatID = kAudioFormatLinearPCM;
  input_format.mFormatFlags = kAudioFormatFlagIsFloat;
  input_format.mBitsPerChannel = 8 * bytes_per_sample;
  input_format.mChannelsPerFrame = audio_stream_info_.number_of_channels;
  input_format.mBytesPerFrame = bytes_per_frame;
  input_format.mFramesPerPacket = 1;
  input_format.mBytesPerPacket =
      input_format.mBytesPerFrame * input_format.mFramesPerPacket;

  AudioChannelLayout channel_layout = {0};
  if (audio_stream_info_.number_of_channels == 1) {
    channel_layout.mChannelLayoutTag = kAudioChannelLayoutTag_Mono;
  } else if (audio_stream_info_.number_of_channels == 2) {
    channel_layout.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
  } else if (audio_stream_info_.number_of_channels == 6) {
    channel_layout.mChannelLayoutTag = kAudioChannelLayoutTag_EAC_6_0_A;
  }

  OSStatus status = CMAudioFormatDescriptionCreate(
      NULL, &input_format, sizeof(channel_layout), &channel_layout, 0, NULL,
      NULL, &format_description);
  if (status != 0) {
    RecordOSError("CreateAudioFormatDescription", status);
    return false;
  }

  const int kSilenceBufferSize = 24 * 1024;
  static std::vector<uint8_t> silence_buffer(kSilenceBufferSize, 0);

  size_t silence_frames = kSilenceBufferSize / bytes_per_frame;
  CMBlockBufferRef block;
  status = CMBlockBufferCreateWithMemoryBlock(
      NULL, silence_buffer.data(), silence_frames * bytes_per_frame,
      kCFAllocatorNull, NULL, 0, silence_frames * bytes_per_frame, 0, &block);
  if (status != 0) {
    RecordOSError("BlockBufferCreate", status);
    CFRelease(format_description);
    return false;
  }

  status = CMAudioSampleBufferCreateWithPacketDescriptions(
      NULL, block, true, NULL, NULL, format_description, silence_frames,
      CMTimeMake(timestamp, 1000000), NULL, sample_buffer);
  CFRelease(format_description);
  CFRelease(block);
  if (status != 0) {
    RecordOSError("CreateSampleBuffer", status);
    return false;
  }
  *frames_in_buffer = silence_frames;
  return true;
}

void AVAudioSampleBufferBuilder::RecordOSError(const char* action,
                                               OSStatus status) {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  SB_DCHECK(status != 0);

  std::stringstream ss;
  ss << action << " failed with error " << status;
  RecordError(ss.str());
}

void AVAudioSampleBufferBuilder::RecordError(const std::string& message) {
  SB_DCHECK(thread_checker_.CalledOnValidThread());
  error_message_ = message;
  error_occurred_ = true;
}

}  // namespace starboard
