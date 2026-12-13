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

package dev.cobalt.coat;

import static dev.cobalt.util.Log.TAG;

import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.media.tv.TvContract;
import android.net.Uri;
import android.os.Build;
import androidx.annotation.RequiresApi;
import dev.cobalt.util.Log;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Pattern;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * "TizenTube" channel on the Android TV home screen, filled with the videos recommended on the
 * YouTube home page.
 *
 * <p>The page sends them as JSON, already filtered for adult content (see
 * third_party/blink/renderer/core/dom/tizentube_launcher_script.h), through
 * h5vcc.tizentube.SetLauncherRecommendations(). Each video opens
 * https://www.youtube.com/watch?v=ID in this app. An empty list empties the channel, which the
 * launcher then hides.
 *
 * <p>Uses the framework TvContract (Android 8.0+); apps need no permission to manage their own
 * preview channels. Devices without a TV provider (phones, old launchers) are skipped.
 */
public final class TizenTubeLauncherChannel {
  private static final String PREFS = "tizentube_launcher";
  private static final String KEY_CHANNEL_ID = "channel_id";
  private static final String KEY_PROGRAM_IDS = "program_ids";
  private static final String KEY_LAST_JSON = "last_json";
  private static final String CHANNEL_PROVIDER_ID = "tizentube_recommendations";
  private static final int MAX_PROGRAMS = 15;
  private static final Pattern VIDEO_ID = Pattern.compile("[A-Za-z0-9_-]{11}");

  private static final ExecutorService sExecutor = Executors.newSingleThreadExecutor();

  private TizenTubeLauncherChannel() {}

  /** Updates the channel in the background. */
  public static void update(Context context, String json) {
    if (Build.VERSION.SDK_INT < Build.VERSION_CODES.O || context == null || json == null) {
      return;
    }
    final Context appContext = context.getApplicationContext();
    sExecutor.execute(
        () -> {
          try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
              updateNow(appContext, json);
            }
          } catch (RuntimeException e) {
            // SecurityException, IllegalArgumentException... on launchers without channels.
            Log.w(TAG, "TizenTube launcher: channel update failed", e);
          }
        });
  }

  @RequiresApi(Build.VERSION_CODES.O)
  private static void updateNow(Context context, String json) {
    PackageManager pm = context.getPackageManager();
    if (!pm.hasSystemFeature(PackageManager.FEATURE_LEANBACK)) {
      return;
    }
    SharedPreferences prefs = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    if (json.equals(prefs.getString(KEY_LAST_JSON, null))) {
      return;
    }
    List<ContentValues> programs = parse(context, json);

    ContentResolver resolver = context.getContentResolver();
    long channelId = prefs.getLong(KEY_CHANNEL_ID, -1);
    if (channelId != -1 && !channelExists(resolver, channelId)) {
      channelId = -1;
    }
    if (channelId == -1) {
      if (programs.isEmpty()) {
        prefs.edit().putString(KEY_LAST_JSON, json).apply();
        return;
      }
      channelId = createChannel(context, resolver);
      if (channelId == -1) {
        return;
      }
      prefs.edit().putLong(KEY_CHANNEL_ID, channelId).remove(KEY_PROGRAM_IDS).apply();
    }

    // Replace the previous programs.
    String previous = prefs.getString(KEY_PROGRAM_IDS, "");
    for (String id : previous.split(",")) {
      if (id.isEmpty()) continue;
      try {
        resolver.delete(TvContract.buildPreviewProgramUri(Long.parseLong(id)), null, null);
      } catch (RuntimeException e) {
        Log.w(TAG, "TizenTube launcher: could not delete program " + id, e);
      }
    }
    StringBuilder ids = new StringBuilder();
    int weight = programs.size();
    for (ContentValues values : programs) {
      values.put(TvContract.PreviewPrograms.COLUMN_CHANNEL_ID, channelId);
      values.put(TvContract.PreviewPrograms.COLUMN_WEIGHT, weight--);
      Uri uri = resolver.insert(TvContract.PreviewPrograms.CONTENT_URI, values);
      if (uri != null) {
        if (ids.length() > 0) ids.append(',');
        ids.append(ContentUris.parseId(uri));
      }
    }
    prefs.edit().putString(KEY_PROGRAM_IDS, ids.toString()).putString(KEY_LAST_JSON, json).apply();
    Log.i(TAG, "TizenTube launcher: channel updated with " + programs.size() + " video(s)");
  }

  @RequiresApi(Build.VERSION_CODES.O)
  private static List<ContentValues> parse(Context context, String json) {
    List<ContentValues> out = new ArrayList<>();
    try {
      JSONObject root = new JSONObject(json);
      if (root.optInt("v") != 1) return out;
      JSONArray items = root.optJSONArray("items");
      if (items == null) return out;
      for (int i = 0; i < items.length() && out.size() < MAX_PROGRAMS; i++) {
        JSONObject item = items.optJSONObject(i);
        if (item == null) continue;
        String id = item.optString("id");
        String title = item.optString("title");
        String thumb = item.optString("thumb");
        if (!VIDEO_ID.matcher(id).matches() || title.isEmpty() || !thumb.startsWith("https://")) {
          continue;
        }
        Intent intent =
            new Intent(Intent.ACTION_VIEW, Uri.parse("https://www.youtube.com/watch?v=" + id))
                .setPackage(context.getPackageName());
        ContentValues values = new ContentValues();
        values.put(TvContract.PreviewPrograms.COLUMN_TYPE, TvContract.PreviewPrograms.TYPE_CLIP);
        values.put(TvContract.PreviewPrograms.COLUMN_TITLE, title);
        String channel = item.optString("channel");
        if (!channel.isEmpty()) {
          values.put(TvContract.PreviewPrograms.COLUMN_SHORT_DESCRIPTION, channel);
        }
        values.put(TvContract.PreviewPrograms.COLUMN_POSTER_ART_URI, thumb);
        values.put(
            TvContract.PreviewPrograms.COLUMN_POSTER_ART_ASPECT_RATIO,
            TvContract.PreviewPrograms.ASPECT_RATIO_16_9);
        values.put(
            TvContract.PreviewPrograms.COLUMN_INTENT_URI, intent.toUri(Intent.URI_INTENT_SCHEME));
        values.put(TvContract.PreviewPrograms.COLUMN_INTERNAL_PROVIDER_ID, id);
        if (item.optBoolean("live")) {
          values.put(TvContract.PreviewPrograms.COLUMN_LIVE, 1);
        } else {
          long seconds = parseDuration(item.optString("duration"));
          if (seconds > 0) {
            values.put(TvContract.PreviewPrograms.COLUMN_DURATION_MILLIS, seconds * 1000);
          }
        }
        out.add(values);
      }
    } catch (org.json.JSONException e) {
      Log.w(TAG, "TizenTube launcher: bad recommendations JSON", e);
    }
    return out;
  }

  /** "1:02:03" or "12:34" to seconds, 0 if unknown. */
  static long parseDuration(String text) {
    if (text == null || text.isEmpty()) return 0;
    long total = 0;
    for (String part : text.split(":")) {
      try {
        total = total * 60 + Long.parseLong(part.trim());
      } catch (NumberFormatException e) {
        return 0;
      }
    }
    return total;
  }

  @RequiresApi(Build.VERSION_CODES.O)
  private static boolean channelExists(ContentResolver resolver, long channelId) {
    try (Cursor c =
        resolver.query(
            TvContract.buildChannelUri(channelId),
            new String[] {TvContract.Channels._ID},
            null,
            null,
            null)) {
      return c != null && c.moveToFirst();
    } catch (RuntimeException e) {
      return false;
    }
  }

  @RequiresApi(Build.VERSION_CODES.O)
  private static long createChannel(Context context, ContentResolver resolver) {
    Intent open =
        context.getPackageManager().getLeanbackLaunchIntentForPackage(context.getPackageName());
    if (open == null) {
      open = context.getPackageManager().getLaunchIntentForPackage(context.getPackageName());
    }
    ContentValues values = new ContentValues();
    values.put(TvContract.Channels.COLUMN_TYPE, TvContract.Channels.TYPE_PREVIEW);
    values.put(TvContract.Channels.COLUMN_DISPLAY_NAME, "TizenTube");
    values.put(TvContract.Channels.COLUMN_INTERNAL_PROVIDER_ID, CHANNEL_PROVIDER_ID);
    if (open != null) {
      values.put(TvContract.Channels.COLUMN_APP_LINK_INTENT_URI, open.toUri(Intent.URI_INTENT_SCHEME));
    }
    Uri uri = resolver.insert(TvContract.Channels.CONTENT_URI, values);
    if (uri == null) {
      Log.w(TAG, "TizenTube launcher: this launcher does not accept channels");
      return -1;
    }
    long channelId = ContentUris.parseId(uri);
    storeLogo(context, resolver, channelId);
    // The app's first channel is shown without asking; later ones need the user's OK.
    try {
      TvContract.requestChannelBrowsable(context, channelId);
    } catch (RuntimeException e) {
      Log.w(TAG, "TizenTube launcher: requestChannelBrowsable failed", e);
    }
    Log.i(TAG, "TizenTube launcher: channel " + channelId + " created");
    return channelId;
  }

  @RequiresApi(Build.VERSION_CODES.O)
  private static void storeLogo(Context context, ContentResolver resolver, long channelId) {
    try {
      Drawable icon = context.getPackageManager().getApplicationIcon(context.getApplicationInfo());
      Bitmap bitmap = Bitmap.createBitmap(320, 320, Bitmap.Config.ARGB_8888);
      Canvas canvas = new Canvas(bitmap);
      icon.setBounds(0, 0, 320, 320);
      icon.draw(canvas);
      try (OutputStream os = resolver.openOutputStream(TvContract.buildChannelLogoUri(channelId))) {
        if (os != null) bitmap.compress(Bitmap.CompressFormat.PNG, 100, os);
      }
    } catch (Exception e) {
      Log.w(TAG, "TizenTube launcher: could not store the channel logo", e);
    }
  }
}
