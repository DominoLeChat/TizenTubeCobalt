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

import static com.google.common.truth.Truth.assertThat;

import dev.cobalt.util.PerformanceProfile.Tier;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.robolectric.RobolectricTestRunner;
import org.robolectric.annotation.Config;

/** Unit tests for {@link PerformanceProfile}. */
@RunWith(RobolectricTestRunner.class)
@Config(manifest = Config.NONE)
public class PerformanceProfileTest {
  private static final int MB = 1024;

  @Test
  public void testTierFor() {
    assertThat(PerformanceProfile.tierFor(0)).isEqualTo(Tier.STANDARD);
    assertThat(PerformanceProfile.tierFor(-1)).isEqualTo(Tier.STANDARD);
    assertThat(PerformanceProfile.tierFor(900 * MB)).isEqualTo(Tier.LOW);
    assertThat(PerformanceProfile.tierFor(1024 * MB)).isEqualTo(Tier.LOW);
    assertThat(PerformanceProfile.tierFor(1400 * MB)).isEqualTo(Tier.STANDARD);
    // A "2 GB" device such as the 2019 SHIELD TV reports less than 2048 MB.
    assertThat(PerformanceProfile.tierFor(1800 * MB)).isEqualTo(Tier.AMPLE);
    assertThat(PerformanceProfile.tierFor(3 * 1024 * MB)).isEqualTo(Tier.AMPLE);
  }

  @Test
  public void testLowTierRequests720pUi() {
    Map<String, String> switches = PerformanceProfile.applyToJavaSwitches(null, Tier.LOW, false);
    assertThat(switches).containsKey(JavaSwitches.FORCE_720P_UI_ON_1GB_DEVICES);
    assertThat(switches).doesNotContainKey(JavaSwitches.FORCE_GPU_MEM_AVAILABLE_MB);
    assertThat(PerformanceProfile.getCommandLineArgs(Tier.LOW, 4)).isEmpty();
  }

  @Test
  public void testStandardTierKeepsUpstreamDefaults() {
    Map<String, String> switches =
        PerformanceProfile.applyToJavaSwitches(null, Tier.STANDARD, false);
    assertThat(switches).isEmpty();
    assertThat(PerformanceProfile.getCommandLineArgs(Tier.STANDARD, 8)).isEmpty();
  }

  @Test
  public void testAmpleTierRaisesGpuBudgetOn32BitOnly() {
    assertThat(PerformanceProfile.applyToJavaSwitches(null, Tier.AMPLE, false))
        .containsEntry(JavaSwitches.FORCE_GPU_MEM_AVAILABLE_MB, "128");
    assertThat(PerformanceProfile.applyToJavaSwitches(null, Tier.AMPLE, true))
        .doesNotContainKey(JavaSwitches.FORCE_GPU_MEM_AVAILABLE_MB);
  }

  @Test
  public void testExistingSwitchesWin() {
    Map<String, String> input = new HashMap<>();
    input.put(JavaSwitches.FORCE_GPU_MEM_AVAILABLE_MB, "96");
    Map<String, String> switches = PerformanceProfile.applyToJavaSwitches(input, Tier.AMPLE, false);
    assertThat(switches).containsEntry(JavaSwitches.FORCE_GPU_MEM_AVAILABLE_MB, "96");
    // The caller's map is not modified.
    assertThat(input).hasSize(1);
  }

  @Test
  public void testAmpleTierArgs() {
    List<String> args = PerformanceProfile.getCommandLineArgs(Tier.AMPLE, 4);
    assertThat(args).contains("--disable-features=CobaltV8OptimizeForSize");
    assertThat(args).contains("--js-flags=--concurrent-marking");

    List<String> dualCore = PerformanceProfile.getCommandLineArgs(Tier.AMPLE, 2);
    assertThat(dualCore).contains("--disable-features=CobaltV8OptimizeForSize");
    assertThat(dualCore).doesNotContain("--js-flags=--concurrent-marking");
  }

  @Test
  public void testAmple32BitGpuBudgetReachesCommandLine() {
    List<String> args =
        JavaSwitches.getExtraCommandLineArgs(
            PerformanceProfile.applyToJavaSwitches(null, Tier.AMPLE, false), true);
    assertThat(args).contains("--force-gpu-mem-available-mb=128");
  }
}
