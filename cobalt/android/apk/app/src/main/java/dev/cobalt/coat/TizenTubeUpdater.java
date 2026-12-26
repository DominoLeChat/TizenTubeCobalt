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

package dev.cobalt.coat;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.util.Log;
import androidx.annotation.Nullable;
import androidx.core.content.FileProvider;
import dev.cobalt.util.ReleaseVersions;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.ref.WeakReference;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Background updater for TizenTube Cobalt.
 *
 * <p>Some time after startup (never during it), and then every few hours while the app runs, it
 * asks GitHub for the latest release of {@link #RELEASE_REPO} on the chosen channel: "stable" (the
 * default) is the latest release, "beta" is the highest version, pre-releases included. When that
 * release is newer than the installed version, it downloads its universal APK (32 and 64-bit, see
 * {@link ReleaseVersions#pickAsset}) in the background, checks it (size, package name, version
 * code) and then offers it in a dialog with an "Install" button, which opens the system package
 * installer directly: no adb and no waiting.
 *
 * <p>The menus are in the page: tizentube_updates_script.h sets the channel, asks whether an update
 * is already downloaded and starts checks (through h5vcc.tizentube.InstallAppFromURL with the
 * {@code tizentube-updater:} URLs below). Its "Install" button, like the TizenTube userscript's
 * "Update now", installs the downloaded file at once instead of downloading it again.
 *
 * <p>Logcat tag: TTUpdater.
 */
public final class TizenTubeUpdater {
  private static final String TAG = "TTUpdater";

  /** GitHub repository whose releases are installed, as in tizentube_updates_script.h. */
  public static final String RELEASE_REPO = "DominoLeChat/TizenTubeCobalt";

  private static final String RELEASES_API =
      "https://api.github.com/repos/" + RELEASE_REPO + "/releases";

  /** h5vcc.tizentube.InstallAppFromURL() commands used by tizentube_updates_script.h. */
  private static final String COMMAND_PREFIX = "tizentube-updater:";

  /** True: this app installs its updates (false on Apple TV, which has no such commands). */
  public static final String COMMAND_SUPPORTED = COMMAND_PREFIX + "supported";

  /** Whether an update is downloaded; the caller then offers it itself. */
  public static final String COMMAND_READY = COMMAND_PREFIX + "ready";

  /** Followed by a version: whether that version is downloaded. */
  public static final String COMMAND_HAS = COMMAND_PREFIX + "has:";

  /** Whether an update is being downloaded, or about to be. */
  public static final String COMMAND_DOWNLOADING = COMMAND_PREFIX + "downloading";

  /** Background check, at most one every 30 minutes and never during startup. */
  public static final String COMMAND_CHECK = COMMAND_PREFIX + "check";

  /** Check asked by the user: at once. */
  public static final String COMMAND_CHECK_NOW = COMMAND_PREFIX + "check-now";

  /** Followed by "stable" or "beta": sets the update channel. */
  public static final String COMMAND_CHANNEL = COMMAND_PREFIX + "channel:";

  private static final String CHANNEL_BETA = "beta";

  /** First check after startup: late enough not to compete with the app's own startup. */
  private static final long FIRST_CHECK_DELAY_MS = 45_000;

  /** Later checks while the app keeps running (TV apps can stay alive for days). */
  private static final long PERIODIC_CHECK_MS = 6 * 60 * 60 * 1000L;

  /** No two GitHub queries closer than this, whatever asks for them. */
  private static final long MIN_CHECK_INTERVAL_MS = 30 * 60 * 1000L;

  /** While audio plays, the install dialog waits and asks again this much later. */
  private static final long PROMPT_RETRY_MS = 60_000;

  /** Delay before offering an update that was downloaded during an earlier run. */
  private static final long STARTUP_PROMPT_DELAY_MS = 20_000;

  /** After "Later", the update is offered again when the app comes back after this long. */
  private static final long REPROMPT_AFTER_MS = 12 * 60 * 60 * 1000L;

  private static final long MAX_CRASH_REPORT_AGE_MS = 7 * 24 * 60 * 60 * 1000L;
  private static final long MAX_CRASH_REPORTS_BYTES = 5 * 1024 * 1024;

  private static final int CONNECT_TIMEOUT_MS = 15_000;
  private static final int READ_TIMEOUT_MS = 30_000;

  private static final String PREFS = "tizentube_updater";
  private static final String PREF_LAST_CHECK = "last_check_ms";
  private static final String PREF_BETA_CHANNEL = "beta_channel";

  /** Version of the downloaded update if it was a pre-release when it was downloaded. */
  private static final String PREF_DOWNLOADED_BETA = "downloaded_beta";

  private static TizenTubeUpdater sInstance;

  private final Context mAppContext;
  private final Handler mMainHandler = new Handler(Looper.getMainLooper());
  private final ScheduledExecutorService mExecutor;
  private final File mUpdateDir;
  private final long mCreatedAtMs = SystemClock.elapsedRealtime();

  private WeakReference<Activity> mActivity = new WeakReference<>(null);
  private final Runnable mPromptRunnable = this::maybePrompt;
  private boolean mStarted;
  private long mLastPromptMs;
  private volatile boolean mUserscriptOffered;
  @Nullable private AlertDialog mDialog;

  /** Downloaded and verified update, or null. Guarded by this. */
  @Nullable private Ready mReady;

  /** Download URL the userscript asked to install while the download was still running. */
  @Nullable private volatile String mInstallWhenReady;

  private volatile boolean mDownloading;

  /** A check asked by the user is waiting to run: more requests would only repeat it. */
  private final AtomicBoolean mUserCheckQueued = new AtomicBoolean();

  private static final class Ready {
    final File file;
    final String version;
    final String url;

    Ready(File file, String version, String url) {
      this.file = file;
      this.version = version;
      this.url = url;
    }
  }

  public static synchronized TizenTubeUpdater getInstance(Context context) {
    if (sInstance == null) {
      sInstance = new TizenTubeUpdater(context.getApplicationContext());
    }
    return sInstance;
  }

  private TizenTubeUpdater(Context appContext) {
    mAppContext = appContext;
    mUpdateDir = updateDir(appContext);
    mExecutor =
        Executors.newSingleThreadScheduledExecutor(
            r -> {
              Thread t =
                  new Thread(
                      () -> {
                        Process.setThreadPriority(Process.THREAD_PRIORITY_BACKGROUND);
                        r.run();
                      },
                      "TTUpdater");
              t.setDaemon(true);
              return t;
            });
  }

  /** Called from CobaltActivity.onStart(). */
  public void onActivityStarted(Activity activity) {
    mActivity = new WeakReference<>(activity);
    if (!mStarted) {
      mStarted = true;
      // Everything below runs off the UI thread and after the app has started.
      mExecutor.execute(this::restoreDownloadedUpdate);
      mExecutor.scheduleWithFixedDelay(
          () -> check(false), FIRST_CHECK_DELAY_MS, PERIODIC_CHECK_MS, TimeUnit.MILLISECONDS);
    }
    if (mInstallWhenReady == null) {
      // At startup, or back from the background: offer the update if one is waiting.
      schedulePrompt(STARTUP_PROMPT_DELAY_MS);
    }
  }

  /** Called from CobaltActivity.onStop(). */
  public void onActivityStopped(Activity activity) {
    if (mActivity.get() == activity) {
      mMainHandler.removeCallbacks(mPromptRunnable);
      if (mDialog != null) {
        // Not answered: offer it again when the app comes back.
        dismissDialog();
        mLastPromptMs = 0;
      }
    }
  }

  /**
   * Handles h5vcc.tizentube.InstallAppFromURL(): a command above, or the URL of an APK to install.
   * Returns the answer of the commands that ask something; true otherwise when the request was
   * accepted.
   */
  public boolean handleInstallRequest(String url) {
    if (url == null || url.isEmpty()) {
      return false;
    }
    if (COMMAND_SUPPORTED.equals(url)) {
      return true;
    }
    if (COMMAND_DOWNLOADING.equals(url)) {
      return mDownloading || mUserCheckQueued.get();
    }
    if (url.startsWith(COMMAND_HAS)) {
      Ready ready = getReady();
      return ready != null && ready.version.equals(url.substring(COMMAND_HAS.length()));
    }
    if (url.startsWith(COMMAND_CHANNEL)) {
      setBetaChannel(CHANNEL_BETA.equals(url.substring(COMMAND_CHANNEL.length())));
      return true;
    }
    if (COMMAND_CHECK_NOW.equals(url)) {
      checkNow();
      return true;
    }
    if (COMMAND_READY.equals(url)) {
      boolean ready = getReady() != null;
      if (ready) {
        // The userscript shows its own update menu; don't show ours on top of it.
        mUserscriptOffered = true;
      }
      return ready;
    }
    if (COMMAND_CHECK.equals(url)) {
      // The userscript asks a few seconds after startup: keep the startup free of updater
      // traffic and check once FIRST_CHECK_DELAY_MS has passed.
      long sinceStart = SystemClock.elapsedRealtime() - mCreatedAtMs;
      mExecutor.schedule(
          () -> check(false),
          Math.max(0, FIRST_CHECK_DELAY_MS - sinceStart),
          TimeUnit.MILLISECONDS);
      return true;
    }
    if (url.startsWith(COMMAND_PREFIX)) {
      return false; // Unknown command, not a URL.
    }
    Ready ready = getReady();
    if (ready != null && (url.equals(ready.url) || isSameRelease(url, ready.version))) {
      mMainHandler.post(() -> launchInstaller(ready.file));
      return true;
    }
    // Not downloaded yet: download now, then open the installer as soon as it is ready.
    mInstallWhenReady = url;
    checkNow();
    return true;
  }

  private void checkNow() {
    if (mUserCheckQueued.compareAndSet(false, true)) {
      mExecutor.execute(
          () -> {
            mUserCheckQueued.set(false);
            check(true);
          });
    }
  }

  private SharedPreferences prefs() {
    return mAppContext.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
  }

  private boolean isBetaChannel() {
    return prefs().getBoolean(PREF_BETA_CHANNEL, false);
  }

  private void setBetaChannel(boolean beta) {
    if (beta == isBetaChannel()) {
      return;
    }
    Log.i(TAG, "Update channel: " + (beta ? "beta" : "stable"));
    prefs().edit().putBoolean(PREF_BETA_CHANNEL, beta).apply();
    // What was downloaded may not belong to the new channel: the check offers it again if it does
    // (the file is kept until then).
    setReady(null);
    checkNow();
  }

  private static File updateDir(Context context) {
    return new File(context.getFilesDir(), "updates");
  }

  private static boolean isSameRelease(String url, String version) {
    // Not the file name: "-v2.6.7-" is also the start of "-v2.6.7-beta.2-".
    return url.contains("/v" + version + "/");
  }

  private synchronized Ready getReady() {
    if (mReady != null && !mReady.file.isFile()) {
      mReady = null;
    }
    return mReady;
  }

  private synchronized void setReady(@Nullable Ready ready) {
    mReady = ready;
  }

  // ---------------------------------------------------------------------------------------------
  // Background work (mExecutor thread).

  /**
   * Frees the storage that the app no longer needs: installed or unusable update files, and old
   * crash reports. Runs after every install (AppUpdatedReceiver) and at every start.
   */
  static void deleteLeftovers(Context context) {
    // The updater of the first versions downloaded to files/downloaded_app.apk.
    new File(context.getFilesDir(), "downloaded_app.apk").delete();
    File[] files = updateDir(context).listFiles();
    String current = installedVersionName(context);
    for (int i = 0; files != null && i < files.length; i++) {
      String name = files[i].getName();
      String version = name.endsWith(".apk") ? versionFromFileName(name) : null;
      if (version == null || !ReleaseVersions.isNewer(version, current)) {
        // Installed already, or a partial download.
        Log.i(TAG, "Deleting " + name + " (" + files[i].length() + " bytes)");
        files[i].delete();
      }
    }
    deleteOldCrashReports(new File(context.getCacheDir(), "crashpad"));
  }

  /**
   * Crashpad never prunes its reports on Android TV ("--no-periodic-tasks" in crashpad_android.cc):
   * keep the recent ones only, up to MAX_CRASH_REPORTS_BYTES.
   */
  private static void deleteOldCrashReports(File database) {
    List<File> reports = new ArrayList<>();
    for (String dir : new String[] {"new", "pending", "completed"}) {
      File[] files = new File(database, dir).listFiles(File::isFile);
      if (files != null) {
        Collections.addAll(reports, files);
      }
    }
    // Sorted by a copy of the dates, which another process could change meanwhile.
    Map<File, Long> dates = new HashMap<>();
    for (File f : reports) {
      dates.put(f, f.lastModified());
    }
    Collections.sort(reports, (a, b) -> Long.compare(dates.get(b), dates.get(a)));
    long oldest = System.currentTimeMillis() - MAX_CRASH_REPORT_AGE_MS;
    long total = 0;
    for (File f : reports) {
      total += f.length();
      if (total > MAX_CRASH_REPORTS_BYTES || dates.get(f) < oldest) {
        f.delete();
      }
    }
  }

  /** Finds an update downloaded during an earlier run, and removes the stale ones. */
  private void restoreDownloadedUpdate() {
    deleteLeftovers(mAppContext);
    File[] files = mUpdateDir.listFiles();
    if (files == null) {
      return;
    }
    String downloadedBeta = isBetaChannel() ? "" : prefs().getString(PREF_DOWNLOADED_BETA, "");
    for (File f : files) {
      String version = versionFromFileName(f.getName());
      if (version != null && version.equals(downloadedBeta)) {
        // Not for the stable channel, unless the next check says that it was promoted.
        continue;
      }
      if (version != null && getReady() == null && verifyApk(f, version)) {
        Log.i(TAG, "Update " + version + " downloaded earlier is ready to install");
        setReady(new Ready(f, version, ""));
      } else {
        f.delete();
      }
    }
  }

  /** The latest release of the channel, or null if it has none. */
  @Nullable
  private static JSONObject fetchLatestRelease(boolean beta, boolean is64Bit) throws Exception {
    if (!beta) {
      return new JSONObject(httpGetString(RELEASES_API + "/latest"));
    }
    JSONArray releases = new JSONArray(httpGetString(RELEASES_API + "?per_page=30"));
    List<JSONObject> candidates = new ArrayList<>();
    List<String> tags = new ArrayList<>();
    for (int i = 0; i < releases.length(); i++) {
      JSONObject release = releases.getJSONObject(i);
      if (!release.optBoolean("draft")
          && ReleaseVersions.pickAsset(assetNames(release), is64Bit) >= 0) {
        candidates.add(release);
        tags.add(release.optString("tag_name", ""));
      }
    }
    int index = ReleaseVersions.newest(tags);
    return index < 0 ? null : candidates.get(index);
  }

  private static List<String> assetNames(JSONObject release) throws Exception {
    JSONArray assets = release.optJSONArray("assets");
    List<String> names = new ArrayList<>();
    for (int i = 0; assets != null && i < assets.length(); i++) {
      names.add(assets.getJSONObject(i).optString("name", ""));
    }
    return names;
  }

  /** Asks GitHub for the latest release of the channel and downloads it if it is newer. */
  private void check(boolean userRequested) {
    try {
      SharedPreferences prefs = prefs();
      long now = System.currentTimeMillis();
      long last = prefs.getLong(PREF_LAST_CHECK, 0);
      if (!userRequested && now - last >= 0 && now - last < MIN_CHECK_INTERVAL_MS) {
        Log.i(TAG, "Last update check was less than 30 minutes ago, skipping");
        return;
      }
      prefs.edit().putLong(PREF_LAST_CHECK, now).apply();

      boolean beta = isBetaChannel();
      boolean is64Bit = Process.is64Bit();
      JSONObject release = fetchLatestRelease(beta, is64Bit);
      String tag = release == null ? "" : release.optString("tag_name", "");
      String current = installedVersionName();
      if (!ReleaseVersions.isNewer(tag, current)) {
        Log.i(TAG, "Up to date (installed " + current + ", latest release " + tag + ")");
        mInstallWhenReady = null;
        // Anything downloaded was withdrawn or belongs to the other channel.
        setReady(null);
        deleteOtherUpdates(null);
        return;
      }
      String version = tag.startsWith("v") ? tag.substring(1) : tag;
      Ready ready = getReady();
      if (ready != null && ready.version.equals(version)) {
        onUpdateReady(ready);
        return;
      }

      int index = ReleaseVersions.pickAsset(assetNames(release), is64Bit);
      if (index < 0) {
        Log.w(TAG, "Release " + tag + " has no APK for " + (is64Bit ? "arm64" : "arm"));
        return;
      }
      JSONObject asset = release.getJSONArray("assets").getJSONObject(index);
      String url = asset.getString("browser_download_url");
      long size = asset.optLong("size", -1);
      // The universal APK (32 and 64-bit) since v2.3.0, one APK per architecture before.
      String flavor =
          ReleaseVersions.isUniversalApk(asset.optString("name", ""))
              ? "universal"
              : (is64Bit ? "arm64" : "arm");

      // Kept by a change of channel or an earlier run, else downloaded.
      File apk = new File(mUpdateDir, apkFileName(version, flavor));
      if (!apk.isFile() || !verifyApk(apk, version)) {
        mDownloading = true;
        try {
          apk = download(url, size, apk);
        } finally {
          mDownloading = false;
        }
        if (apk == null) {
          return;
        }
        if (!verifyApk(apk, version)) {
          apk.delete();
          return;
        }
      }
      prefs
          .edit()
          .putString(PREF_DOWNLOADED_BETA, release.optBoolean("prerelease") ? version : "")
          .apply();
      deleteOtherUpdates(apk);
      if (beta != isBetaChannel()) {
        // The channel changed during the download: the check it queued decides.
        return;
      }
      Ready downloaded = new Ready(apk, version, url);
      setReady(downloaded);
      Log.i(TAG, "Update " + version + " downloaded and verified: " + apk);
      onUpdateReady(downloaded);
    } catch (Exception e) {
      Log.w(TAG, "Update check failed: " + e);
      // The user asked for this install now, not whenever a later check succeeds.
      mInstallWhenReady = null;
    }
  }

  private void onUpdateReady(Ready ready) {
    if (mInstallWhenReady != null) {
      mInstallWhenReady = null;
      mMainHandler.post(() -> launchInstaller(ready.file));
    } else {
      mMainHandler.post(mPromptRunnable);
    }
  }

  @Nullable
  private File download(String url, long expectedSize, File target) throws IOException {
    if (!mUpdateDir.isDirectory() && !mUpdateDir.mkdirs()) {
      throw new IOException("Cannot create " + mUpdateDir);
    }
    File partial = new File(mUpdateDir, target.getName() + ".part");
    partial.delete();
    Log.i(TAG, "Downloading " + url);
    HttpURLConnection conn = open(url);
    long total = 0;
    try (InputStream in = conn.getInputStream();
        OutputStream out = new FileOutputStream(partial)) {
      byte[] buffer = new byte[64 * 1024];
      int n;
      while ((n = in.read(buffer)) != -1) {
        out.write(buffer, 0, n);
        total += n;
      }
    } catch (IOException e) {
      // Connection lost or storage full: don't keep the space until the next attempt.
      partial.delete();
      throw e;
    } finally {
      conn.disconnect();
    }
    if (total == 0 || (expectedSize > 0 && total != expectedSize)) {
      Log.w(TAG, "Incomplete download: " + total + " of " + expectedSize + " bytes");
      partial.delete();
      return null;
    }
    target.delete();
    if (!partial.renameTo(target)) {
      partial.delete();
      throw new IOException("Cannot rename " + partial);
    }
    return target;
  }

  /** The APK must be this app, in the expected and a higher version. */
  private boolean verifyApk(File apk, String version) {
    PackageManager pm = mAppContext.getPackageManager();
    PackageInfo info = pm.getPackageArchiveInfo(apk.getAbsolutePath(), 0);
    if (info == null) {
      Log.w(TAG, apk + " is not a valid APK");
      return false;
    }
    if (!mAppContext.getPackageName().equals(info.packageName)) {
      Log.w(TAG, apk + " is for another app: " + info.packageName);
      return false;
    }
    long installedCode = installedVersionCode();
    long apkCode = versionCodeOf(info);
    if (apkCode <= installedCode) {
      Log.w(TAG, apk + " has version code " + apkCode + ", installed " + installedCode);
      return false;
    }
    if (info.versionName != null && !info.versionName.equals(version)) {
      Log.w(TAG, apk + " is version " + info.versionName + ", expected " + version);
      return false;
    }
    return true;
  }

  private void deleteOtherUpdates(@Nullable File keep) {
    File[] files = mUpdateDir.listFiles();
    if (files == null) {
      return;
    }
    for (File f : files) {
      if (!f.equals(keep)) {
        f.delete();
      }
    }
  }

  private static String apkFileName(String version, String flavor) {
    return "TizenTubeCobalt-v" + version + "-" + flavor + ".apk";
  }

  @Nullable
  private static String versionFromFileName(String name) {
    // TizenTubeCobalt-vX.Y.Z-universal.apk (or -arm.apk / -arm64.apk); X.Y.Z-beta.N for a beta.
    int start = name.indexOf("-v");
    int end = name.lastIndexOf('-');
    if (start < 0 || end <= start) {
      return null;
    }
    String version = name.substring(start + 2, end);
    return ReleaseVersions.parse(version) != null ? version : null;
  }

  private static HttpURLConnection open(String url) throws IOException {
    HttpURLConnection conn = (HttpURLConnection) new URL(url).openConnection();
    conn.setConnectTimeout(CONNECT_TIMEOUT_MS);
    conn.setReadTimeout(READ_TIMEOUT_MS);
    conn.setInstanceFollowRedirects(true);
    conn.setRequestProperty("User-Agent", "TizenTubeCobalt-Updater");
    conn.setRequestProperty("Accept", "application/vnd.github+json, application/octet-stream");
    int code = conn.getResponseCode();
    if (code != HttpURLConnection.HTTP_OK) {
      conn.disconnect();
      throw new IOException("HTTP " + code + " for " + url);
    }
    return conn;
  }

  private static String httpGetString(String url) throws IOException {
    HttpURLConnection conn = open(url);
    try (InputStream in = conn.getInputStream()) {
      java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
      byte[] buffer = new byte[8192];
      int n;
      while ((n = in.read(buffer)) != -1) {
        out.write(buffer, 0, n);
      }
      return new String(out.toByteArray(), StandardCharsets.UTF_8);
    } finally {
      conn.disconnect();
    }
  }

  private String installedVersionName() {
    return installedVersionName(mAppContext);
  }

  private static String installedVersionName(Context context) {
    try {
      String name =
          context.getPackageManager().getPackageInfo(context.getPackageName(), 0).versionName;
      return name != null ? name : "";
    } catch (PackageManager.NameNotFoundException e) {
      return "";
    }
  }

  private long installedVersionCode() {
    try {
      return versionCodeOf(
          mAppContext.getPackageManager().getPackageInfo(mAppContext.getPackageName(), 0));
    } catch (PackageManager.NameNotFoundException e) {
      return Long.MAX_VALUE;
    }
  }

  @SuppressWarnings("deprecation")
  private static long versionCodeOf(PackageInfo info) {
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
      return info.getLongVersionCode();
    }
    return info.versionCode;
  }

  // ---------------------------------------------------------------------------------------------
  // UI (main thread).

  private void schedulePrompt(long delayMs) {
    mMainHandler.removeCallbacks(mPromptRunnable);
    mMainHandler.postDelayed(mPromptRunnable, delayMs);
  }

  private void maybePrompt() {
    Ready ready = getReady();
    Activity activity = mActivity.get();
    if (ready == null || mUserscriptOffered || mDialog != null) {
      return;
    }
    long now = System.currentTimeMillis();
    if (mLastPromptMs != 0 && now - mLastPromptMs < REPROMPT_AFTER_MS) {
      return;
    }
    if (activity == null || activity.isFinishing() || activity.isDestroyed()) {
      return; // onActivityStarted() asks again.
    }
    if (isBusy(activity) || !activity.hasWindowFocus()) {
      // Never interrupt a video or another dialog: ask again later.
      schedulePrompt(PROMPT_RETRY_MS);
      return;
    }
    mLastPromptMs = now;
    boolean fr = Locale.getDefault().getLanguage().equals("fr");
    String version = ready.version;
    if (version.contains("-beta.")) {
      version = version.replace("-beta.", fr ? " bêta " : " beta ");
    }
    String title = fr ? "Mise à jour prête" : "Update ready";
    String message =
        fr
            ? "TizenTube Cobalt "
                + version
                + " a été téléchargée en arrière-plan.\n\nVersion installée : "
                + installedVersionName()
                + "\n\nL'installation prend quelques secondes, puis relancez l'application."
            : "TizenTube Cobalt "
                + version
                + " was downloaded in the background.\n\nInstalled version: "
                + installedVersionName()
                + "\n\nInstalling takes a few seconds; then open the app again.";
    try {
      mDialog =
          new AlertDialog.Builder(activity, android.R.style.Theme_DeviceDefault_Dialog_Alert)
              .setTitle(title)
              .setMessage(message)
              .setPositiveButton(
                  fr ? "Installer" : "Install", (d, w) -> launchInstaller(ready.file))
              .setNegativeButton(fr ? "Plus tard" : "Later", (d, w) -> d.dismiss())
              .setOnDismissListener(d -> mDialog = null)
              .create();
      mDialog.show();
      mDialog.getButton(AlertDialog.BUTTON_POSITIVE).requestFocus();
    } catch (RuntimeException e) {
      Log.w(TAG, "Cannot show the update dialog: " + e);
      mDialog = null;
    }
  }

  /** True while audio plays (a video is running): the dialog would interrupt it. */
  private static boolean isBusy(Activity activity) {
    AudioManager am = (AudioManager) activity.getSystemService(Context.AUDIO_SERVICE);
    return am != null && am.isMusicActive();
  }

  private void dismissDialog() {
    if (mDialog != null) {
      try {
        mDialog.dismiss();
      } catch (RuntimeException e) {
        // The window is already gone.
      }
      mDialog = null;
    }
  }

  private void launchInstaller(File apk) {
    try {
      Uri uri =
          FileProvider.getUriForFile(
              mAppContext, mAppContext.getPackageName() + ".fileprovider", apk);
      Intent intent = new Intent(Intent.ACTION_VIEW);
      intent.setDataAndType(uri, "application/vnd.android.package-archive");
      intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION | Intent.FLAG_ACTIVITY_NEW_TASK);
      Activity activity = mActivity.get();
      if (activity != null && !activity.isFinishing()) {
        activity.startActivity(intent);
      } else {
        mAppContext.startActivity(intent);
      }
      Log.i(TAG, "Package installer opened for " + apk.getName());
    } catch (RuntimeException e) {
      Log.e(TAG, "Failed to open the package installer", e);
    }
  }
}
