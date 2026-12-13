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

#include "cobalt/browser/tizentube_launcher/tizentube_launcher.h"

#import <Foundation/Foundation.h>
#import <TVServices/TVServices.h>

#include "base/logging.h"

namespace cobalt {
namespace tizentube {

namespace {

// Same rule in the extension (ContentProvider.swift): the group is named
// after the app's bundle identifier, so that a re-signed copy (other bundle
// identifier) keeps working without code changes.
NSURL* SharedFileURL() {
  NSString* bundle_id = NSBundle.mainBundle.bundleIdentifier;
  if (bundle_id.length == 0) {
    return nil;
  }
  NSString* group = [@"group." stringByAppendingString:bundle_id];
  NSURL* container = [NSFileManager.defaultManager
      containerURLForSecurityApplicationGroupIdentifier:group];
  return [container URLByAppendingPathComponent:@"recommendations.json"];
}

}  // namespace

void SetTopShelfRecommendations(const std::string& json) {
  NSData* data = [NSData dataWithBytes:json.data() length:json.size()];
  // Small file, written off the renderer thread.
  dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
    NSURL* url = SharedFileURL();
    if (!url) {
      LOG(INFO) << "[TizenTube launcher] no App Group container, the Top "
                   "Shelf keeps its static image";
      return;
    }
    NSError* error = nil;
    if (![data writeToURL:url options:NSDataWritingAtomic error:&error]) {
      LOG(WARNING) << "[TizenTube launcher] could not write "
                   << url.path.UTF8String << ": "
                   << error.localizedDescription.UTF8String;
      return;
    }
    LOG(INFO) << "[TizenTube launcher] Top Shelf recommendations updated ("
              << data.length << " bytes)";
    dispatch_async(dispatch_get_main_queue(), ^{
      [TVTopShelfContentProvider topShelfContentDidChange];
    });
  });
}

}  // namespace tizentube
}  // namespace cobalt
