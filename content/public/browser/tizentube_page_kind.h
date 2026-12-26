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

#ifndef CONTENT_PUBLIC_BROWSER_TIZENTUBE_PAGE_KIND_H_
#define CONTENT_PUBLIC_BROWSER_TIZENTUBE_PAGE_KIND_H_

#include <string_view>

namespace content {

// YouTube on TV is a single page: the screen it shows is in the fragment of
// the address, e.g. https://www.youtube.com/tv#/watch?v=<id>. These helpers
// take that fragment, without the '#' (GURL::ref()).

constexpr std::string_view TizenTubePagePath(std::string_view fragment) {
  return fragment.substr(0, fragment.find_first_of("?&"));
}

// The screen of a video that the user started.
constexpr bool IsTizenTubeWatchPage(std::string_view fragment) {
  return TizenTubePagePath(fragment) == "/watch";
}

// A screen with lists of videos (home, subscriptions, search, channels...):
// what plays there is the preview of the selected video. Unknown screens are
// not in this list on purpose, so that a video there is never taken for a
// preview.
constexpr bool IsTizenTubeBrowsePage(std::string_view fragment) {
  const std::string_view path = TizenTubePagePath(fragment);
  return path.empty() || path == "/" || path == "/browse" ||
         path == "/search" || path == "/channel";
}

}  // namespace content

#endif  // CONTENT_PUBLIC_BROWSER_TIZENTUBE_PAGE_KIND_H_
