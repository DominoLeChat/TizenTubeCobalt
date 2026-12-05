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

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.VisibleForTesting;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.chromium.base.BuildInfo;
import org.chromium.base.Log;
import org.chromium.base.SysUtils;

/**
 * Picks runtime tuning from the device's RAM and CPU count.
 *
 * <p>Upstream Cobalt ships one memory-first configuration for every Android TV device and lets
 * Google's server-side experiments (Kimono/Finch) adjust it per device. TizenTube Cobalt has no
 * such server, so every device keeps the most conservative settings, which cost UI speed on
 * devices that have memory to spare and do nothing for the weakest ones. This class applies the
 * device-class defaults those experiments were built for:
 *
 * <ul>
 *   <li>LOW (1 GB of RAM or less): draw the UI at 720p on 1080p+ screens
 *       (JavaSwitches.FORCE_720P_UI_ON_1GB_DEVICES), which lowers the image decode and layout
 *       work of the web app. Everything else stays memory-first.
 *   <li>STANDARD (between LOW and AMPLE): upstream defaults.
 *   <li>AMPLE (about 2 GB of RAM or more): V8 runs without --optimize-for-size, so hot JavaScript
 *       is optimized as it is in Chrome; with 4+ cores V8 also marks the heap on a background
 *       thread instead of pausing the UI thread; 32-bit builds get a 128 MB instead of 64 MB GPU
 *       memory budget, so fewer tiles are evicted and re-rastered while scrolling.
 * </ul>
 *
 * <p>Experiment values that are already set in the Java switches always win.
 */
public final class PerformanceProfile {
  private static final String TAG = "TTPerfProfile";

  /** Device classes, from the weakest to the strongest. */
  public enum Tier {
    LOW,
    STANDARD,
    AMPLE
  }

  /**
   * RAM above which a device is AMPLE. /proc/meminfo MemTotal of a "2 GB" device is reported
   * after kernel and carve-out reservations (typically 1.7 to 1.9 GB), so the threshold sits
   * well below 2 GB.
   */
  @VisibleForTesting static final int AMPLE_RAM_THRESHOLD_KB = 1536 * 1024;

  /** Minimum CPU count before V8 marking is moved to a background thread. */
  @VisibleForTesting static final int CONCURRENT_MARKING_MIN_CPUS = 4;

  /** GPU memory budget given to 32-bit builds on AMPLE devices (upstream default: 64). */
  @VisibleForTesting static final String AMPLE_32BIT_GPU_MEM_MB = "128";

  private PerformanceProfile() {} // Prevent instantiation.

  /** Returns the tier of a device with the given physical RAM (KB, <= 0 when unknown). */
  @NonNull
  public static Tier tierFor(int physicalRamKb) {
    if (physicalRamKb <= 0) {
      // Unknown: keep the upstream defaults.
      return Tier.STANDARD;
    }
    if (physicalRamKb <= DeviceUtil.ONE_GB_RAM_THRESHOLD_KB) {
      return Tier.LOW;
    }
    if (physicalRamKb >= AMPLE_RAM_THRESHOLD_KB) {
      return Tier.AMPLE;
    }
    return Tier.STANDARD;
  }

  /** Returns the tier of this device. */
  @NonNull
  public static Tier currentTier() {
    return tierFor(SysUtils.amountOfPhysicalMemoryKB());
  }

  /**
   * Returns a copy of {@code javaSwitches} with the defaults of {@code tier} added. Keys already
   * present are left untouched.
   */
  @NonNull
  public static Map<String, String> applyToJavaSwitches(
      @Nullable Map<String, String> javaSwitches, @NonNull Tier tier, boolean is64Bit) {
    Map<String, String> result = new HashMap<>();
    if (javaSwitches != null) {
      result.putAll(javaSwitches);
    }
    switch (tier) {
      case LOW:
        // JavaSwitches only acts on it on 1 GB devices with a 1080p or larger display.
        putIfAbsent(result, JavaSwitches.FORCE_720P_UI_ON_1GB_DEVICES, "true");
        break;
      case AMPLE:
        if (!is64Bit) {
          putIfAbsent(result, JavaSwitches.FORCE_GPU_MEM_AVAILABLE_MB, AMPLE_32BIT_GPU_MEM_MB);
        }
        break;
      case STANDARD:
        break;
    }
    return result;
  }

  /**
   * Returns the command line arguments of {@code tier}, in the form CommandLineOverrideHelper
   * merges (later --js-flags values override the defaults).
   */
  @NonNull
  public static List<String> getCommandLineArgs(@NonNull Tier tier, int cpuCount) {
    List<String> args = new ArrayList<>();
    if (tier != Tier.AMPLE) {
      return args;
    }
    // Upstream says disabling it "unlocks better UI performance" at a memory cost
    // (base/features.h, kCobaltV8OptimizeForSize).
    args.add("--disable-features=CobaltV8OptimizeForSize");
    if (cpuCount >= CONCURRENT_MARKING_MIN_CPUS) {
      // Overrides --no-concurrent-marking from CommandLineOverrideHelper: shorter GC pauses on
      // the main thread, which is where focus moves and animations run.
      args.add("--js-flags=--concurrent-marking");
    }
    return args;
  }

  /** Builds the Java switches and command line arguments for this device and logs the choice. */
  @NonNull
  public static List<String> getExtraCommandLineArgs(@Nullable Map<String, String> javaSwitches) {
    if (!JavaSwitches.shouldApplyExperimentConfigs()) {
      // Safe mode after repeated crashes at startup: same fallback as experiments.
      Log.w(TAG, "Crash streak detected: performance profile not applied.");
      return JavaSwitches.getExtraCommandLineArgs(javaSwitches, false);
    }
    int ramKb = SysUtils.amountOfPhysicalMemoryKB();
    Tier tier = tierFor(ramKb);
    int cpuCount = Runtime.getRuntime().availableProcessors();
    boolean is64Bit = "arm64".equals(BuildInfo.getArch()) || "x86_64".equals(BuildInfo.getArch());

    List<String> args = new ArrayList<>(
        JavaSwitches.getExtraCommandLineArgs(applyToJavaSwitches(javaSwitches, tier, is64Bit)));
    List<String> tierArgs = getCommandLineArgs(tier, cpuCount);
    args.addAll(tierArgs);
    Log.i(TAG, "RAM %d MB, %d CPUs, %s: tier %s, extra args %s",
        ramKb / 1024, cpuCount, is64Bit ? "64-bit" : "32-bit", tier, tierArgs);
    return args;
  }

  private static void putIfAbsent(Map<String, String> map, String key, String value) {
    if (!map.containsKey(key)) {
      map.put(key, value);
    }
  }
}
