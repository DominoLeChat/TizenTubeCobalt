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

#include "cobalt/browser/tvos/now_playing_tvos.h"

#import <AVFoundation/AVFoundation.h>
#import <Foundation/Foundation.h>
#import <MediaPlayer/MediaPlayer.h>
#import <UIKit/UIKit.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/containers/flat_map.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/weak_ptr.h"
#include "base/strings/sys_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "content/public/browser/media_session.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/tizentube_page_kind.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "mojo/public/cpp/bindings/receiver.h"
#include "services/media_session/public/cpp/media_image.h"
#include "services/media_session/public/cpp/media_metadata.h"
#include "services/media_session/public/cpp/media_position.h"
#include "services/media_session/public/mojom/media_session.mojom.h"
#include "url/gurl.h"

namespace {

// Commands from MPRemoteCommandCenter, see SBDNowPlayingCommands.
enum RemoteCommand {
  kCommandPlay,
  kCommandPause,
  kCommandTogglePlayPause,
  kCommandNextTrack,
  kCommandPreviousTrack,
  kCommandSeekTo,  // value: position in seconds.
  kCommandSkip,    // value: offset in seconds, negative to go back.
};

constexpr double kSkipIntervalSeconds = 10;

}  // namespace

// Receives the system's remote commands on the main thread and hands them to
// the C++ side on its own sequence.
@interface SBDNowPlayingCommands : NSObject
- (instancetype)initWithHandler:(void (^)(int command, double value))handler;
- (void)setEnabled:(BOOL)enabled
         nextTrack:(BOOL)nextTrack
     previousTrack:(BOOL)previousTrack
          seekable:(BOOL)seekable;
- (void)detach;
@end

@implementation SBDNowPlayingCommands {
  void (^_handler)(int command, double value);
}

- (instancetype)initWithHandler:(void (^)(int command, double value))handler {
  self = [super init];
  if (self) {
    _handler = [handler copy];
    MPRemoteCommandCenter* remote = [MPRemoteCommandCenter sharedCommandCenter];
    remote.skipForwardCommand.preferredIntervals = @[ @(kSkipIntervalSeconds) ];
    remote.skipBackwardCommand.preferredIntervals =
        @[ @(kSkipIntervalSeconds) ];
    [remote.playCommand addTarget:self action:@selector(play:)];
    [remote.pauseCommand addTarget:self action:@selector(pause:)];
    [remote.togglePlayPauseCommand addTarget:self
                                      action:@selector(togglePlayPause:)];
    [remote.nextTrackCommand addTarget:self action:@selector(nextTrack:)];
    [remote.previousTrackCommand addTarget:self
                                    action:@selector(previousTrack:)];
    [remote.changePlaybackPositionCommand
        addTarget:self
           action:@selector(changePlaybackPosition:)];
    [remote.skipForwardCommand addTarget:self action:@selector(skipForward:)];
    [remote.skipBackwardCommand addTarget:self action:@selector(skipBackward:)];
    [self setEnabled:NO nextTrack:NO previousTrack:NO seekable:NO];
  }
  return self;
}

- (void)setEnabled:(BOOL)enabled
         nextTrack:(BOOL)nextTrack
     previousTrack:(BOOL)previousTrack
          seekable:(BOOL)seekable {
  MPRemoteCommandCenter* remote = [MPRemoteCommandCenter sharedCommandCenter];
  remote.playCommand.enabled = enabled;
  remote.pauseCommand.enabled = enabled;
  remote.togglePlayPauseCommand.enabled = enabled;
  remote.nextTrackCommand.enabled = enabled && nextTrack;
  remote.previousTrackCommand.enabled = enabled && previousTrack;
  remote.changePlaybackPositionCommand.enabled = enabled && seekable;
  remote.skipForwardCommand.enabled = enabled && seekable;
  remote.skipBackwardCommand.enabled = enabled && seekable;
}

- (void)detach {
  [[MPRemoteCommandCenter sharedCommandCenter].playCommand removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].pauseCommand removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].togglePlayPauseCommand
      removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].nextTrackCommand
      removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].previousTrackCommand
      removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].changePlaybackPositionCommand
      removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].skipForwardCommand
      removeTarget:self];
  [[MPRemoteCommandCenter sharedCommandCenter].skipBackwardCommand
      removeTarget:self];
  [self setEnabled:NO nextTrack:NO previousTrack:NO seekable:NO];
  _handler = nil;
}

- (MPRemoteCommandHandlerStatus)send:(int)command value:(double)value {
  if (!_handler) {
    return MPRemoteCommandHandlerStatusCommandFailed;
  }
  _handler(command, value);
  return MPRemoteCommandHandlerStatusSuccess;
}

- (MPRemoteCommandHandlerStatus)play:(MPRemoteCommandEvent*)event {
  return [self send:kCommandPlay value:0];
}

- (MPRemoteCommandHandlerStatus)pause:(MPRemoteCommandEvent*)event {
  return [self send:kCommandPause value:0];
}

- (MPRemoteCommandHandlerStatus)togglePlayPause:(MPRemoteCommandEvent*)event {
  return [self send:kCommandTogglePlayPause value:0];
}

- (MPRemoteCommandHandlerStatus)nextTrack:(MPRemoteCommandEvent*)event {
  return [self send:kCommandNextTrack value:0];
}

- (MPRemoteCommandHandlerStatus)previousTrack:(MPRemoteCommandEvent*)event {
  return [self send:kCommandPreviousTrack value:0];
}

- (MPRemoteCommandHandlerStatus)changePlaybackPosition:
    (MPChangePlaybackPositionCommandEvent*)event {
  return [self send:kCommandSeekTo value:event.positionTime];
}

- (MPRemoteCommandHandlerStatus)skipForward:(MPSkipIntervalCommandEvent*)event {
  return [self send:kCommandSkip value:event.interval];
}

- (MPRemoteCommandHandlerStatus)skipBackward:
    (MPSkipIntervalCommandEvent*)event {
  return [self send:kCommandSkip value:-event.interval];
}

@end

namespace cobalt {

namespace {

using media_session::mojom::MediaPlaybackState;
using media_session::mojom::MediaSessionAction;
using media_session::mojom::MediaSessionImageType;
using SuspendType = media_session::mojom::MediaSession::SuspendType;

// YouTube artwork is https://i.ytimg.com/vi/<video id>/<name>.jpg (or vi_webp):
// the video id is the content identifier Home Assistant shows.
std::string VideoIdFromArtwork(const GURL& src) {
  if (!src.is_valid()) {
    return std::string();
  }
  NSString* path = base::SysUTF8ToNSString(src.path());
  NSRegularExpression* re = [NSRegularExpression
      regularExpressionWithPattern:@"^/(?:vi|vi_webp)/([A-Za-z0-9_-]{11})/"
                           options:0
                             error:nil];
  NSTextCheckingResult* match =
      [re firstMatchInString:path options:0 range:NSMakeRange(0, path.length)];
  if (!match) {
    return std::string();
  }
  return base::SysNSStringToUTF8([path substringWithRange:[match rangeAtIndex:1]]);
}

// Largest first: the Now Playing screen shows the artwork in full screen.
std::vector<GURL> ArtworkCandidates(
    const std::vector<media_session::MediaImage>& images) {
  std::vector<std::pair<int, GURL>> sized;
  for (const auto& image : images) {
    if (!image.src.is_valid() || !image.src.SchemeIsHTTPOrHTTPS()) {
      continue;
    }
    int area = 0;
    for (const auto& size : image.sizes) {
      area = std::max(area, size.width() * size.height());
    }
    sized.emplace_back(area, image.src);
  }
  std::stable_sort(sized.begin(), sized.end(),
                   [](const auto& a, const auto& b) { return a.first > b.first; });
  std::vector<GURL> result;
  for (auto& entry : sized) {
    result.push_back(entry.second);
  }
  return result;
}

// tvOS only gives the "Now Playing" slot to an app whose audio session plays
// and is |exclusive| (non-mixable), but such a session also stops the music of
// other apps. So the session is exclusive for videos only: opening the app and
// browsing leave the music alone.
void ConfigureAudioSession(bool exclusive) {
  NSError* error = nil;
  AVAudioSession* session = [AVAudioSession sharedInstance];
  AVAudioSessionCategoryOptions options = 0;
  if (!exclusive) {
    options = AVAudioSessionCategoryOptionMixWithOthers;
  }
  if (![session setCategory:AVAudioSessionCategoryPlayback
                       mode:AVAudioSessionModeMoviePlayback
                    options:options
                      error:&error]) {
    LOG(WARNING) << "[TizenTube now playing] audio session category: "
                 << base::SysNSStringToUTF8(error.localizedDescription);
  }
}

class NowPlayingTvosImpl : public NowPlayingTvos,
                           public content::WebContentsObserver,
                           public media_session::mojom::MediaSessionObserver {
 public:
  explicit NowPlayingTvosImpl(content::WebContents* web_contents)
      : content::WebContentsObserver(web_contents),
        task_runner_(base::SequencedTaskRunner::GetCurrentDefault()) {
    ConfigureAudioSession(/*exclusive=*/false);
    base::WeakPtr<NowPlayingTvosImpl> weak = weak_factory_.GetWeakPtr();
    scoped_refptr<base::SequencedTaskRunner> runner = task_runner_;
    void (^handler)(int, double) = ^(int command, double value) {
      runner->PostTask(FROM_HERE,
                       base::BindOnce(&NowPlayingTvosImpl::OnRemoteCommand,
                                      weak, command, value));
    };
    commands_ = [[SBDNowPlayingCommands alloc] initWithHandler:handler];
    RunOnMain(^{
      [MPNowPlayingInfoCenter defaultCenter].nowPlayingInfo = nil;
    });
    content::MediaSession::Get(web_contents)
        ->AddObserver(receiver_.BindNewPipeAndPassRemote());
    LOG(INFO) << "[TizenTube now playing] observing the media session";
  }

  ~NowPlayingTvosImpl() override {
    SBDNowPlayingCommands* commands = commands_;
    commands_ = nil;
    dispatch_async(dispatch_get_main_queue(), ^{
      [commands detach];
      [MPNowPlayingInfoCenter defaultCenter].nowPlayingInfo = nil;
    });
  }

  // content::WebContentsObserver:
  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override {
    // Also called when only the fragment changes (YouTube's screens).
    if (navigation_handle->IsInPrimaryMainFrame() &&
        navigation_handle->HasCommitted()) {
      UpdateAudioSession();
    }
  }

  void WebContentsDestroyed() override {
    receiver_.reset();
    is_controllable_ = false;
    metadata_.reset();
    Publish();
  }

  // media_session::mojom::MediaSessionObserver:
  void MediaSessionInfoChanged(
      media_session::mojom::MediaSessionInfoPtr info) override {
    if (!info) {
      return;
    }
    is_controllable_ = info->is_controllable;
    is_playing_ = info->playback_state == MediaPlaybackState::kPlaying;
    UpdateAudioSession();
    Publish();
  }

  void MediaSessionMetadataChanged(
      const std::optional<media_session::MediaMetadata>& metadata) override {
    metadata_ = metadata;
    Publish();
  }

  void MediaSessionActionsChanged(
      const std::vector<MediaSessionAction>& actions) override {
    actions_ = std::set<MediaSessionAction>(actions.begin(), actions.end());
    Publish();
  }

  void MediaSessionImagesChanged(
      const base::flat_map<MediaSessionImageType,
                           std::vector<media_session::MediaImage>>& images)
      override {
    std::vector<GURL> candidates;
    auto it = images.find(MediaSessionImageType::kArtwork);
    if (it != images.end()) {
      candidates = ArtworkCandidates(it->second);
    }
    std::string video_id =
        candidates.empty() ? std::string() : VideoIdFromArtwork(candidates[0]);
    for (size_t i = 1; video_id.empty() && i < candidates.size(); ++i) {
      video_id = VideoIdFromArtwork(candidates[i]);
    }
    if (candidates == artwork_candidates_) {
      return;
    }
    artwork_candidates_ = candidates;
    video_id_ = video_id;
    artwork_ = nil;
    ++artwork_generation_;
    Publish();
    LoadArtwork(0, artwork_generation_);
  }

  void MediaSessionPositionChanged(
      const std::optional<media_session::MediaPosition>& position) override {
    position_ = position;
    Publish();
  }

 private:
  // Makes the audio session exclusive when a video is started, and mixable
  // again once it is over and its screen is closed.
  void UpdateAudioSession() {
    if (!web_contents()) {
      return;
    }
    const std::string fragment = web_contents()->GetLastCommittedURL().ref();
    bool exclusive = is_exclusive_;
    if (content::IsTizenTubeWatchPage(fragment) ||
        (is_playing_ && !content::IsTizenTubeBrowsePage(fragment))) {
      // Set when the screen opens, before the sound starts: changing it during
      // playback could interrupt the sound.
      exclusive = true;
    } else if (!is_controllable_) {
      exclusive = false;
    }
    if (exclusive == is_exclusive_) {
      return;
    }
    is_exclusive_ = exclusive;
    ConfigureAudioSession(exclusive);
    LOG(INFO) << "[TizenTube now playing] audio session "
              << (exclusive ? "exclusive" : "mixable");
  }

  static void RunOnMain(dispatch_block_t block) {
    if ([NSThread isMainThread]) {
      block();
    } else {
      dispatch_async(dispatch_get_main_queue(), block);
    }
  }

  void OnRemoteCommand(int command, double value) {
    content::MediaSession* session =
        web_contents() ? content::MediaSession::GetIfExists(web_contents())
                       : nullptr;
    if (!session) {
      return;
    }
    LOG(INFO) << "[TizenTube now playing] remote command " << command << " "
              << value;
    switch (command) {
      case kCommandPlay:
        session->Resume(SuspendType::kUI);
        break;
      case kCommandPause:
        session->Suspend(SuspendType::kUI);
        break;
      case kCommandTogglePlayPause:
        if (is_playing_) {
          session->Suspend(SuspendType::kUI);
        } else {
          session->Resume(SuspendType::kUI);
        }
        break;
      case kCommandNextTrack:
        session->NextTrack();
        break;
      case kCommandPreviousTrack:
        session->PreviousTrack();
        break;
      case kCommandSeekTo:
        session->SeekTo(base::Seconds(std::max(0.0, value)));
        break;
      case kCommandSkip:
        session->Seek(base::Seconds(value));
        break;
      default:
        break;
    }
  }

  void LoadArtwork(size_t index, int generation) {
    if (index >= artwork_candidates_.size()) {
      return;
    }
    NSURL* url = [NSURL
        URLWithString:base::SysUTF8ToNSString(artwork_candidates_[index].spec())];
    if (!url) {
      LoadArtwork(index + 1, generation);
      return;
    }
    base::WeakPtr<NowPlayingTvosImpl> weak = weak_factory_.GetWeakPtr();
    scoped_refptr<base::SequencedTaskRunner> runner = task_runner_;
    NSURLSessionDataTask* task = [[NSURLSession sharedSession]
          dataTaskWithURL:url
        completionHandler:^(NSData* data, NSURLResponse* response,
                            NSError* error) {
          NSInteger status =
              [response isKindOfClass:[NSHTTPURLResponse class]]
                  ? static_cast<NSHTTPURLResponse*>(response).statusCode
                  : 0;
          UIImage* image = (!error && status == 200 && data.length > 0)
                               ? [UIImage imageWithData:data]
                               : nil;
          runner->PostTask(
              FROM_HERE,
              base::BindOnce(&NowPlayingTvosImpl::OnArtworkLoaded, weak, index,
                             generation, image));
        }];
    [task resume];
  }

  void OnArtworkLoaded(size_t index, int generation, UIImage* image) {
    if (generation != artwork_generation_) {
      return;
    }
    if (!image) {
      // e.g. maxresdefault.jpg does not exist for every video.
      LoadArtwork(index + 1, generation);
      return;
    }
    artwork_ = image;
    Publish();
  }

  void Publish() {
    const bool active = is_controllable_ && metadata_.has_value();
    bool seekable = false;
    NSMutableDictionary<NSString*, id>* info = nil;
    if (active) {
      info = [NSMutableDictionary dictionary];
      NSString* title = base::SysUTF16ToNSString(metadata_->title);
      NSString* artist = base::SysUTF16ToNSString(metadata_->artist);
      NSString* album = base::SysUTF16ToNSString(metadata_->album);
      info[MPMediaItemPropertyTitle] = title;
      if (artist.length) {
        info[MPMediaItemPropertyArtist] = artist;
      }
      if (album.length) {
        info[MPMediaItemPropertyAlbumTitle] = album;
      }
      info[MPNowPlayingInfoPropertyMediaType] =
          @(MPNowPlayingInfoMediaTypeVideo);
      if (!video_id_.empty()) {
        NSString* video_id = base::SysUTF8ToNSString(video_id_);
        info[MPNowPlayingInfoPropertyExternalContentIdentifier] = video_id;
      }
      info[MPNowPlayingInfoPropertyDefaultPlaybackRate] = @(1.0);
      double rate = 0;
      if (position_.has_value()) {
        const base::TimeDelta duration = position_->duration();
        if (duration.is_positive() && !duration.is_max() &&
            !duration.is_inf()) {
          seekable = true;
          info[MPMediaItemPropertyPlaybackDuration] =
              @(duration.InSecondsF());
          info[MPNowPlayingInfoPropertyElapsedPlaybackTime] =
              @(std::clamp(position_->GetPosition().InSecondsF(), 0.0,
                           duration.InSecondsF()));
        } else {
          info[MPNowPlayingInfoPropertyIsLiveStream] = @YES;
        }
        rate = position_->playback_rate();
      }
      if (is_playing_) {
        info[MPNowPlayingInfoPropertyPlaybackRate] =
            @(rate > 0 ? rate : 1.0);
      } else {
        info[MPNowPlayingInfoPropertyPlaybackRate] = @(0.0);
      }
      UIImage* artwork = artwork_;
      if (artwork) {
        info[MPMediaItemPropertyArtwork] = [[MPMediaItemArtwork alloc]
            initWithBoundsSize:artwork.size
                requestHandler:^UIImage*(CGSize size) {
                  return artwork;
                }];
      }
    }
    seekable = seekable && actions_.count(MediaSessionAction::kSeekTo);
    const bool next = actions_.count(MediaSessionAction::kNextTrack) > 0;
    const bool previous =
        actions_.count(MediaSessionAction::kPreviousTrack) > 0;
    const bool playing = is_playing_;
    SBDNowPlayingCommands* commands = commands_;
    NSDictionary* published = info ? [info copy] : nil;
    RunOnMain(^{
      [commands setEnabled:active
                 nextTrack:next
             previousTrack:previous
                  seekable:seekable];
      if (active && playing) {
        [[AVAudioSession sharedInstance] setActive:YES error:nil];
      }
      [MPNowPlayingInfoCenter defaultCenter].nowPlayingInfo = published;
    });

    std::string summary =
        active ? base::SysNSStringToUTF8(
                     [NSString stringWithFormat:@"%@ / %@ / %@ / %@",
                                                published[MPMediaItemPropertyTitle],
                                                published[MPMediaItemPropertyArtist],
                                                playing ? @"playing" : @"paused",
                                                artwork_ ? @"artwork" : @"no artwork"])
               : std::string("cleared");
    if (summary != last_summary_) {
      last_summary_ = summary;
      LOG(INFO) << "[TizenTube now playing] " << summary;
    }
  }

  scoped_refptr<base::SequencedTaskRunner> task_runner_;
  mojo::Receiver<media_session::mojom::MediaSessionObserver> receiver_{this};
  SBDNowPlayingCommands* __strong commands_ = nil;

  bool is_exclusive_ = false;
  bool is_controllable_ = false;
  bool is_playing_ = false;
  std::optional<media_session::MediaMetadata> metadata_;
  std::set<MediaSessionAction> actions_;
  std::optional<media_session::MediaPosition> position_;
  std::vector<GURL> artwork_candidates_;
  std::string video_id_;
  UIImage* __strong artwork_ = nil;
  int artwork_generation_ = 0;
  std::string last_summary_;

  base::WeakPtrFactory<NowPlayingTvosImpl> weak_factory_{this};
};

}  // namespace

// static
std::unique_ptr<NowPlayingTvos> NowPlayingTvos::Create(
    content::WebContents* web_contents) {
  return std::make_unique<NowPlayingTvosImpl>(web_contents);
}

}  // namespace cobalt
