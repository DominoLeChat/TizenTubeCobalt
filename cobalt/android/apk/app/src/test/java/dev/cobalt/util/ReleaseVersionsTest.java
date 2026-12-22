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

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.junit.runners.JUnit4;

/** Unit tests for {@link ReleaseVersions}. */
@RunWith(JUnit4.class)
public class ReleaseVersionsTest {
  @Test
  public void testParse() {
    assertArrayEquals(new int[] {2, 0, 7, 99}, ReleaseVersions.parse("v2.0.7"));
    assertArrayEquals(new int[] {2, 0, 7, 99}, ReleaseVersions.parse("2.0.7"));
    assertArrayEquals(new int[] {10, 12, 3, 99}, ReleaseVersions.parse(" v10.12.3 "));
    assertArrayEquals(new int[] {2, 6, 7, 2}, ReleaseVersions.parse("v2.6.7-beta.2"));
    assertNull(ReleaseVersions.parse("v2.6.7-beta.0"));
    assertNull(ReleaseVersions.parse("v2.6.7-beta.99"));
    assertNull(ReleaseVersions.parse("v2.6.7-rc.1"));
    assertNull(ReleaseVersions.parse(null));
    assertNull(ReleaseVersions.parse(""));
    assertNull(ReleaseVersions.parse("v2.0"));
    assertNull(ReleaseVersions.parse("v2.0.7-beta"));
    assertNull(ReleaseVersions.parse("unknown"));
  }

  @Test
  public void testIsNewer() {
    assertTrue(ReleaseVersions.isNewer("v2.0.7", "2.0.6"));
    assertTrue(ReleaseVersions.isNewer("v2.1.0", "2.0.9"));
    assertTrue(ReleaseVersions.isNewer("v2.0.10", "2.0.9")); // Numeric, not text, order.
    assertTrue(ReleaseVersions.isNewer("v3.0.0", "2.9.9"));
    assertFalse(ReleaseVersions.isNewer("v2.0.7", "2.0.7"));
    assertFalse(ReleaseVersions.isNewer("v2.0.6", "2.0.7"));
    // Betas come before their stable version.
    assertTrue(ReleaseVersions.isNewer("v2.6.7-beta.1", "2.6.6"));
    assertTrue(ReleaseVersions.isNewer("v2.6.7-beta.10", "2.6.7-beta.2"));
    assertTrue(ReleaseVersions.isNewer("v2.6.7", "2.6.7-beta.10"));
    assertTrue(ReleaseVersions.isNewer("v2.6.8-beta.1", "2.6.7"));
    assertFalse(ReleaseVersions.isNewer("v2.6.7-beta.2", "2.6.7"));
    assertFalse(ReleaseVersions.isNewer("v2.6.7-beta.2", "2.6.7-beta.2"));
    // Malformed tags or versions never trigger an update.
    assertFalse(ReleaseVersions.isNewer("nightly", "2.0.7"));
    assertFalse(ReleaseVersions.isNewer("v2.0.8", "unknown"));
    assertFalse(ReleaseVersions.isNewer(null, "2.0.7"));
  }

  @Test
  public void testNewestIsTheHighestVersion() {
    // Beta channel: GitHub lists releases by date, test builds have other tags.
    assertEquals(
        2, ReleaseVersions.newest(Arrays.asList("cleanup-test1", "v2.6.6", "v2.7.0", "v2.6.10")));
    assertEquals(0, ReleaseVersions.newest(Arrays.asList("v2.6.10", "v2.6.9")));
    assertEquals(-1, ReleaseVersions.newest(Collections.singletonList("cleanup-test1")));
    assertEquals(-1, ReleaseVersions.newest(Collections.<String>emptyList()));
  }

  @Test
  public void testVersionCodeMatchesReleaseWorkflow() {
    // .github/workflows/tizentube_apk.yaml.
    assertEquals(2060702L, ReleaseVersions.versionCodeOf("v2.6.7-beta.2"));
    assertEquals(2060799L, ReleaseVersions.versionCodeOf("2.6.7"));
    assertEquals(2060801L, ReleaseVersions.versionCodeOf("2.6.8-beta.1"));
    assertEquals(-1L, ReleaseVersions.versionCodeOf("2.1"));
  }

  @Test
  public void testPickAssetKeepsTheInstalledArchitecture() {
    List<String> assets =
        Arrays.asList(
            "TizenTubeCobalt-v2.0.7-arm64.apk", "TizenTubeCobalt-v2.0.7-arm.apk", "notes.txt");
    assertEquals(0, ReleaseVersions.pickAsset(assets, true));
    assertEquals(1, ReleaseVersions.pickAsset(assets, false));

    List<String> reversed =
        Arrays.asList("TizenTubeCobalt-v2.0.7-arm.apk", "TizenTubeCobalt-v2.0.7-arm64.apk");
    assertEquals(1, ReleaseVersions.pickAsset(reversed, true));
    assertEquals(0, ReleaseVersions.pickAsset(reversed, false));

    List<String> only64 = Collections.singletonList("TizenTubeCobalt-v2.0.7-arm64.apk");
    assertEquals(-1, ReleaseVersions.pickAsset(only64, false));
    assertEquals(-1, ReleaseVersions.pickAsset(Collections.<String>emptyList(), true));
  }

  @Test
  public void pickAssetPrefersTheUniversalApk() {
    // Releases since v2.2.0: the universal APK and its copies for the v2.1.x updaters.
    List<String> assets =
        Arrays.asList(
            "TizenTubeCobalt-v2.2.0-arm.apk",
            "TizenTubeCobalt-v2.2.0-arm64.apk",
            "TizenTubeCobalt-v2.2.0.apk",
            "TizenTube-Cobalt-tvOS.ipa");
    assertEquals(2, ReleaseVersions.pickAsset(assets, true));
    assertEquals(2, ReleaseVersions.pickAsset(assets, false));

    List<String> universalOnly =
        Arrays.asList("TizenTube-Cobalt-tvOS.ipa", "TizenTubeCobalt-v2.3.0.apk");
    assertEquals(1, ReleaseVersions.pickAsset(universalOnly, true));
    assertEquals(1, ReleaseVersions.pickAsset(universalOnly, false));

    assertTrue(ReleaseVersions.isUniversalApk("TizenTubeCobalt-v2.2.0.apk"));
    assertFalse(ReleaseVersions.isUniversalApk("TizenTubeCobalt-v2.2.0-arm.apk"));
    assertFalse(ReleaseVersions.isUniversalApk("TizenTubeCobalt-v2.2.0-ARM64.apk"));
    assertFalse(ReleaseVersions.isUniversalApk("TizenTube-Cobalt-tvOS.ipa"));
    assertFalse(ReleaseVersions.isUniversalApk(null));
  }
}
