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
 * <p>Releases are tagged vMAJOR.MINOR.PATCH. Since v2.3.0 they carry one universal APK for 32-bit
 * and 64-bit ARM, TizenTubeCobalt-vX.Y.Z.apk, plus copies of it named like the per-architecture
 * APKs of earlier releases (TizenTubeCobalt-vX.Y.Z-arm.apk and -arm64.apk) for the updaters of
 * v2.1.x, see .github/workflows/tizentube_apk.yaml. No Android dependency, so the rules are unit
 * tested on the JVM.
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

  /**
   * Returns the index of the highest vX.Y.Z in {@code tags}, or -1. Other tags (test builds) are
   * ignored.
   */
  public static int newest(List<String> tags) {
    int best = -1;
    for (int i = 0; i < tags.size(); i++) {
      if (parse(tags.get(i)) != null && (best < 0 || isNewer(tags.get(i), tags.get(best)))) {
        best = i;
      }
    }
    return best;
  }

  /** The Android versionCode the release workflow gives a vX.Y.Z build, or -1. */
  public static long versionCodeOf(String version) {
    int[] v = parse(version);
    if (v == null) {
      return -1;
    }
    return v[0] * 10000L + v[1] * 100L + v[2];
  }

  /** Per-architecture APK names of releases before v2.3.0 (and their copies since). */
  private static final Pattern ARCH_APK = Pattern.compile("-(arm|arm64|x86|x86_64)\\.apk$");

  /**
   * Returns the index of the APK to install from {@code assetNames}, or -1: the universal APK
   * when the release has one, otherwise (releases before v2.3.0) the APK of the running
   * architecture.
   *
   * <p>At each install Android picks, from the universal APK, the libraries of the device's
   * preferred ABI: armeabi-v7a on a device with a 32-bit userspace such as the 2019 SHIELD TV,
   * arm64-v8a on a 64-bit one.
   */
  public static int pickAsset(List<String> assetNames, boolean is64Bit) {
    for (int i = 0; i < assetNames.size(); i++) {
      String name = assetNames.get(i);
      if (isUniversalApk(name)) {
        return i;
      }
    }
    String suffix = is64Bit ? "-arm64.apk" : "-arm.apk";
    for (int i = 0; i < assetNames.size(); i++) {
      String name = assetNames.get(i);
      if (name != null && name.toLowerCase(Locale.US).endsWith(suffix)) {
        return i;
      }
    }
    return -1;
  }

  /** True for the universal APK of a release, TizenTubeCobalt-vX.Y.Z.apk. */
  public static boolean isUniversalApk(String assetName) {
    if (assetName == null) {
      return false;
    }
    String name = assetName.toLowerCase(Locale.US);
    return name.endsWith(".apk") && !ARCH_APK.matcher(name).find();
  }
}
