// Copyright 2026 The Cobalt Authors. All Rights Reserved.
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

package dev.cobalt.util;

import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Release tag and APK asset rules of the TizenTube Cobalt in-app updater.
 *
 * <p>Releases are tagged vMAJOR.MINOR.PATCH and carry one APK per architecture, named
 * TizenTubeCobalt-vX.Y.Z-arm.apk (32-bit) and TizenTubeCobalt-vX.Y.Z-arm64.apk (64-bit), see
 * .github/workflows/tizentube_apk.yaml. No Android dependency, so the rules are unit tested on
 * the JVM.
 */
public final class ReleaseVersions {
  private static final Pattern VERSION =
      Pattern.compile("^v?(\\d{1,4})\\.(\\d{1,4})\\.(\\d{1,4})$");

  private ReleaseVersions() {} // Prevent instantiation.

  /** Returns {major, minor, patch} of "vX.Y.Z" or "X.Y.Z", or null for anything else. */
  public static int[] parse(String version) {
    if (version == null) {
      return null;
    }
    Matcher m = VERSION.matcher(version.trim());
    if (!m.matches()) {
      return null;
    }
    return new int[] {
      Integer.parseInt(m.group(1)), Integer.parseInt(m.group(2)), Integer.parseInt(m.group(3))
    };
  }

  /**
   * Returns true when {@code candidate} is a strictly newer release than {@code current}. A tag
   * or version that is not X.Y.Z is never newer, so a malformed tag cannot cause an update loop.
   */
  public static boolean isNewer(String candidate, String current) {
    int[] a = parse(candidate);
    int[] b = parse(current);
    if (a == null || b == null) {
      return false;
    }
    for (int i = 0; i < 3; i++) {
      if (a[i] != b[i]) {
        return a[i] > b[i];
      }
    }
    return false;
  }

  /** The Android versionCode the release workflow gives a vX.Y.Z build, or -1. */
  public static long versionCodeOf(String version) {
    int[] v = parse(version);
    if (v == null) {
      return -1;
    }
    return v[0] * 10000L + v[1] * 100L + v[2];
  }

  /**
   * Returns the index of the APK for the running architecture in {@code assetNames}, or -1. The
   * update must keep the architecture of the installed APK, not the device's preferred one: the
   * 32-bit build installed on a 64-bit SHIELD must be updated with the 32-bit build.
   */
  public static int pickAsset(List<String> assetNames, boolean is64Bit) {
    String suffix = is64Bit ? "-arm64.apk" : "-arm.apk";
    for (int i = 0; i < assetNames.size(); i++) {
      String name = assetNames.get(i);
      if (name != null && name.toLowerCase(Locale.US).endsWith(suffix)) {
        return i;
      }
    }
    return -1;
  }
}
