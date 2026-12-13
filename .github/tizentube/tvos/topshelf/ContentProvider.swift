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

// TizenTube Top Shelf extension: shows the videos recommended on the YouTube
// home page as a carousel above the app's icon on the Apple TV home screen.
//
// The app writes them, already filtered for adult content, to
// recommendations.json in the App Group container "group.<app bundle id>"
// (cobalt/browser/tizentube_launcher/tizentube_launcher_tvos.mm). Without
// that file (also when the App Group could not be signed), or when it is empty
// or older than a week, the extension shows a single full-screen item with
// the TizenTube background (Background.jpg, 3840x2160) that opens the app.

import Foundation
import TVServices

private struct Recommendations: Decodable {
  struct Item: Decodable {
    let id: String
    let title: String
    let channel: String?
    let duration: String?
    let thumb: String
    let shelf: String?
    let live: Bool?
  }
  let v: Int
  let updated: Double
  let items: [Item]
}

final class ContentProvider: TVTopShelfContentProvider {
  private static let maxAge: TimeInterval = 7 * 24 * 3600
  private static let maxItems = 10

  override func loadTopShelfContent(
      completionHandler: @escaping (TVTopShelfContent?) -> Void) {
    completionHandler(ContentProvider.makeContent() ?? ContentProvider.background())
  }

  // Full-screen TizenTube background, shown instead of recommendations.
  static func background() -> TVTopShelfContent? {
    guard let image = Bundle.main.url(forResource: "Background", withExtension: "jpg"),
          let link = URL(string: "tizentube://open")
    else { return nil }
    let item = TVTopShelfCarouselItem(identifier: "tizentube-background")
    item.title = "TizenTube"
    item.contextTitle = "YouTube sur Apple TV"
    item.setImageURL(image, for: .screenScale1x)
    item.setImageURL(image, for: .screenScale2x)
    item.displayAction = TVTopShelfAction(url: link)
    item.playAction = TVTopShelfAction(url: link)
    return TVTopShelfCarouselContent(style: .actions, items: [item])
  }

  // io.github.dominolechat.tizentube.topshelf -> io.github.dominolechat.tizentube
  static func appBundleIdentifier() -> String? {
    guard let own = Bundle.main.bundleIdentifier,
          let dot = own.lastIndex(of: ".") else { return nil }
    return String(own[..<dot])
  }

  static func makeContent() -> TVTopShelfContent? {
    guard let app = appBundleIdentifier(),
          let container = FileManager.default.containerURL(
              forSecurityApplicationGroupIdentifier: "group." + app),
          let data = try? Data(contentsOf:
              container.appendingPathComponent("recommendations.json")),
          let recs = try? JSONDecoder().decode(Recommendations.self, from: data),
          recs.v == 1
    else { return nil }

    let updated = Date(timeIntervalSince1970: recs.updated / 1000)
    if Date().timeIntervalSince(updated) > maxAge { return nil }

    var items: [TVTopShelfCarouselItem] = []
    for rec in recs.items {
      guard items.count < maxItems, isVideoId(rec.id),
            let image = URL(string: rec.thumb), image.scheme == "https",
            let link = URL(string: "tizentube://watch?v=" + rec.id)
      else { continue }
      let item = TVTopShelfCarouselItem(identifier: rec.id)
      item.title = rec.title
      let shelf = rec.shelf ?? ""
      item.contextTitle = shelf.isEmpty ? "Recommandé pour vous" : shelf
      if let channel = rec.channel, !channel.isEmpty {
        item.summary = channel
        item.namedAttributes = [
          TVTopShelfNamedAttribute(name: "Chaîne", values: [channel])
        ]
      }
      if rec.live != true, let seconds = parseDuration(rec.duration) {
        item.duration = seconds
      }
      item.setImageURL(image, for: .screenScale1x)
      item.setImageURL(image, for: .screenScale2x)
      item.displayAction = TVTopShelfAction(url: link)
      item.playAction = TVTopShelfAction(url: link)
      items.append(item)
    }
    if items.isEmpty { return nil }
    return TVTopShelfCarouselContent(style: .actions, items: items)
  }

  static func isVideoId(_ id: String) -> Bool {
    return id.count == 11 && id.allSatisfy { c in
      c.isASCII && (c.isLetter || c.isNumber || c == "-" || c == "_")
    }
  }

  // "1:02:03" or "12:34" -> seconds.
  static func parseDuration(_ text: String?) -> TimeInterval? {
    guard let text = text, !text.isEmpty else { return nil }
    var total: TimeInterval = 0
    for part in text.split(separator: ":") {
      guard let n = Int(part.trimmingCharacters(in: .whitespaces)) else {
        return nil
      }
      total = total * 60 + TimeInterval(n)
    }
    return total > 0 ? total : nil
  }
}
