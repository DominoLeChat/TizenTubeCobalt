#!/usr/bin/env python3
"""Builds the AltStore source of TizenTube Cobalt for Apple TV.

An AltStore source is a JSON file that sideloading tools (ATVLoadly, AltStore,
SideStore...) read to find an app and its updates. This one lists the GitHub
releases vX.Y.Z (and vX.Y.Z-beta.N) that have TizenTube-Cobalt-tvOS.ipa
attached, newest first. The stable channel (default) leaves pre-releases out; the beta channel has
them too. Drafts and test builds (other tags) are never listed.

The newest IPA is downloaded once to read its Info.plist (bundle identifier,
version, minimum tvOS version, privacy strings), so the source always matches
what is really installed.

Usage:
  python3 .github/tizentube/altstore_source.py --repo OWNER/NAME --output altstore.json
                                               [--channel beta]

Needs the GitHub CLI (`gh`), logged in or with GH_TOKEN set.
Format: https://faq.altstore.io/developers/make-a-source
"""

import argparse
import io
import json
import plistlib
import re
import subprocess
import sys
import urllib.request
import zipfile

IPA_NAME = "TizenTube-Cobalt-tvOS.ipa"
BUNDLE_ID = "io.github.dominolechat.tizentube"
VERSION_TAG = re.compile(r"^v(\d+)\.(\d+)\.(\d+)(?:-beta\.(\d+))?$")
# Sorts after every beta of the same version.
STABLE = 99


def gh_api(path):
  out = subprocess.run(["gh", "api", path], check=True, capture_output=True,
                       text=True).stdout
  return json.loads(out)


def list_releases(repo):
  releases = []
  page = 1
  while True:
    batch = gh_api(f"repos/{repo}/releases?per_page=100&page={page}")
    releases.extend(batch)
    if len(batch) < 100:
      return releases
    page += 1


def ipa_releases(releases, beta):
  """The channel's releases with the IPA attached, newest version first."""
  found = []
  for release in releases:
    match = VERSION_TAG.match(release.get("tag_name", ""))
    if not match or release.get("draft"):
      continue
    if release.get("prerelease") and not beta:
      continue
    asset = next((a for a in release.get("assets", [])
                  if a.get("name") == IPA_NAME and a.get("state") == "uploaded"),
                 None)
    if asset:
      version = tuple(int(n or STABLE) for n in match.groups())
      found.append((version, release, asset))
  found.sort(key=lambda item: item[0], reverse=True)
  return [(release, asset) for _, release, asset in found]


def read_info_plist(url):
  with urllib.request.urlopen(url, timeout=300) as response:
    data = response.read()
  with zipfile.ZipFile(io.BytesIO(data)) as ipa:
    names = [n for n in ipa.namelist()
             if re.fullmatch(r"Payload/[^/]+\.app/Info\.plist", n)]
    if not names:
      raise SystemExit(f"No Payload/*.app/Info.plist in {url}")
    return plistlib.loads(ipa.read(names[0]))


def release_notes(body):
  """The release notes as plain text, without the download/update sections."""
  text = re.sub(r"<!--.*?-->", "", body or "", flags=re.S)
  text = re.split(r"^## .*(Which file|Updating)", text, maxsplit=1,
                  flags=re.M)[0]
  text = re.sub(r"\*\*(.+?)\*\*", r"\1", text)
  text = re.sub(r"\n{3,}", "\n\n", text)
  return text.strip()


def build_source(repo, releases, info, beta):
  raw = f"https://raw.githubusercontent.com/{repo}/main"
  versions = []
  for index, (release, asset) in enumerate(releases):
    version = release["tag_name"][1:]
    # The real build number (CFBundleVersion) of the newest one is set below.
    entry = {
        "version": version,
        "buildVersion": version,
        # ATVLoadly compares dates to spot an update: use the time the IPA was
        # uploaded, with the hour, so two builds of one day are told apart.
        "date": asset.get("updated_at") or release["published_at"],
        "localizedDescription": release_notes(release.get("body")),
        "downloadURL": asset["browser_download_url"],
        "size": asset["size"],
    }
    if index == 0:
      entry["version"] = info.get("CFBundleShortVersionString", version)
      entry["buildVersion"] = info.get("CFBundleVersion", version)
      if info.get("MinimumOSVersion"):
        entry["minOSVersion"] = info["MinimumOSVersion"]
    versions.append(entry)

  privacy = {k: v for k, v in sorted(info.items())
             if k.startswith("NS") and k.endswith("UsageDescription")}
  app = {
      "name": "TizenTube Cobalt",
      "bundleIdentifier": info.get("CFBundleIdentifier", BUNDLE_ID),
      "developerName": "DominoLeChat",
      "subtitle": "No ads, SponsorBlock and DeArrow on your Apple TV.",
      "localizedDescription": (
          "TizenTube Cobalt is a TV app based on Cobalt that improves your "
          "favourite streaming website: no ads, SponsorBlock, DeArrow, speed "
          "control, sound enhancement, video upscale, 4K/8K/HDR badges and a "
          "debug overlay. Hardware VP9 up to 4K60 HDR10 on Apple TV 4K.\n\n"
          "Needs an Apple TV 4K on tvOS 26.2 or later for hardware VP9."),
      "iconURL": f"{raw}/cobalt/shell/android/java/res/mipmap-xxxhdpi/ic_app.png",
      "tintColor": "5E2D53",
      "category": "entertainment",
      "screenshots": [],
      "appPermissions": {"entitlements": [], "privacy": privacy},
      "versions": versions,
  }
  return {
      "name": "TizenTube Cobalt (beta)" if beta else "TizenTube Cobalt",
      "identifier": ("io.github.dominolechat.tizentube.source"
                     + (".beta" if beta else "")),
      "subtitle": ("TizenTube Cobalt for Apple TV, "
                   + ("beta releases." if beta else "stable releases.")),
      "description": (("Beta and stable" if beta else "Stable")
                      + " releases of TizenTube Cobalt for Apple TV, built "
                      f"by GitHub Actions from https://github.com/{repo}."),
      "iconURL": app["iconURL"],
      "headerURL": f"{raw}/.github/assets/TizenTube%20Cobalt%20Banner.png",
      "website": f"https://github.com/{repo}",
      "tintColor": app["tintColor"],
      "featuredApps": [app["bundleIdentifier"]],
      "apps": [app],
      "news": [],
  }


def main():
  parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
  parser.add_argument("--repo", required=True, help="OWNER/NAME")
  parser.add_argument("--output", required=True, help="JSON file to write")
  parser.add_argument("--channel", choices=["stable", "beta"],
                      default="stable", help="beta: pre-releases too")
  args = parser.parse_args()
  beta = args.channel == "beta"

  releases = ipa_releases(list_releases(args.repo), beta)
  if not releases:
    raise SystemExit(f"No {args.channel} release has {IPA_NAME} attached.")
  newest_release, newest_asset = releases[0]
  info = read_info_plist(newest_asset["browser_download_url"])
  if info.get("CFBundleIdentifier") != BUNDLE_ID:
    print(f"::warning::{IPA_NAME} of {newest_release['tag_name']} has bundle "
          f"identifier {info.get('CFBundleIdentifier')}, not {BUNDLE_ID}.",
          file=sys.stderr)
  source = build_source(args.repo, releases, info, beta)
  with open(args.output, "w", encoding="utf-8") as f:
    json.dump(source, f, indent=2, ensure_ascii=False)
    f.write("\n")
  print(f"{args.output}: {len(releases)} version(s), newest "
        f"{newest_release['tag_name']} ({newest_asset['size']} bytes).")


if __name__ == "__main__":
  main()
