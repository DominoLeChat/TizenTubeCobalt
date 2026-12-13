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

#ifndef COBALT_BROWSER_TIZENTUBE_LAUNCHER_TIZENTUBE_LAUNCHER_H_
#define COBALT_BROWSER_TIZENTUBE_LAUNCHER_TIZENTUBE_LAUNCHER_H_

#include <string>

namespace cobalt {
namespace tizentube {

// Stores the recommendations JSON (see
// third_party/blink/renderer/core/dom/tizentube_launcher_script.h) in the
// App Group container shared with the Top Shelf extension,
// "group.<app bundle id>", as recommendations.json, then asks tvOS to reload
// the Top Shelf. Does nothing when the app has no App Group (for example when
// it was signed without the Top Shelf extension).
void SetTopShelfRecommendations(const std::string& json);

}  // namespace tizentube
}  // namespace cobalt

#endif  // COBALT_BROWSER_TIZENTUBE_LAUNCHER_TIZENTUBE_LAUNCHER_H_
