package com.offroadrecomp.android;

import android.content.ActivityNotFoundException;
import android.content.ClipData;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.util.Log;
import android.widget.Toast;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.HttpURLConnection;
import java.net.NoRouteToHostException;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.net.UnknownHostException;
import java.util.ArrayList;
import java.util.List;

import javax.net.ssl.SSLException;

/**
 * SDL's activity, with the two things the game needs that SDL doesn't do: bringing in the
 * player's game files, and requests over HTTPS. src/platform/android.cpp is the other half.
 */
public class OffroadActivity extends SDLActivity {
    private static final String TAG = "OffroadRecomp";
    private static final int PICK_GAMES = 0x4f52;
    /** The largest file taken: every version of the game is well under this. */
    private static final long MOST_BYTES = 64L << 20;

    @Override
    protected String[] getLibraries() {
        // libtcc.so isn't one of these: the game loads it itself, and runs without it.
        return new String[] {"SDL3", "main"};
    }

    @Override
    protected void onDestroy() {
        final boolean over = isFinishing();
        super.onDestroy();  // waits for the game to save and end
        // SDL can't start a second time in the same process, which Android would keep.
        if (over) System.exit(0);
    }

    // --- the player's files ----------------------------------------------------------------

    /** Called from the game's thread. */
    public void pickGames() {
        runOnUiThread(() -> {
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            pick.addCategory(Intent.CATEGORY_OPENABLE);
            pick.setType("*/*");  // Android knows no type for .sfc, .smc and .nes
            pick.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
            try {
                startActivityForResult(pick, PICK_GAMES);
            } catch (ActivityNotFoundException e) {
                Toast.makeText(this, R.string.no_picker, Toast.LENGTH_LONG).show();
            }
        });
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (request != PICK_GAMES) {
            super.onActivityResult(request, result, data);
            return;
        }
        if (result != RESULT_OK || data == null) return;
        final List<Uri> picked = new ArrayList<>();
        ClipData several = data.getClipData();
        if (several != null) {
            for (int i = 0; i < several.getItemCount(); ++i) picked.add(several.getItemAt(i).getUri());
        } else if (data.getData() != null) {
            picked.add(data.getData());
        }
        // It may have to come down from a cloud drive first.
        new Thread(() -> bringIn(picked), "bring in games").start();
    }

    /** Copies all of them before the game hears of any: a split arcade set needs offroad.zip beside it. */
    private void bringIn(List<Uri> picked) {
        File base = getExternalFilesDir(null);
        File roms = new File(base != null ? base : getFilesDir(), "roms");
        List<File> there = new ArrayList<>();
        for (Uri uri : picked) {
            String name = nameOf(uri);
            File to = new File(roms, name);
            File part = new File(roms, name + ".part");
            try {
                if (!roms.isDirectory() && !roms.mkdirs()) throw new IOException("can't make " + roms);
                if (!copy(uri, part)) {
                    say(R.string.too_big, name);
                } else if (!part.renameTo(to)) {
                    throw new IOException("can't write " + to);
                } else {
                    there.add(to);
                }
            } catch (IOException | RuntimeException e) {  // a provider can throw anything
                Log.w(TAG, "Couldn't bring in " + uri, e);
                say(R.string.copy_failed, name);
            }
            if (part.exists() && !part.delete()) Log.w(TAG, "Left behind: " + part);
        }
        for (File f : there) SDLActivity.onNativeDropFile(f.getAbsolutePath());
    }

    private void say(int message, String name) {
        runOnUiThread(() -> Toast.makeText(this, getString(message, name), Toast.LENGTH_LONG).show());
    }

    /** False when it is larger than any version of the game. */
    private boolean copy(Uri from, File to) throws IOException {
        try (InputStream in = getContentResolver().openInputStream(from)) {
            if (in == null) throw new IOException("nothing to read");
            try (OutputStream out = new FileOutputStream(to)) {
                byte[] buf = new byte[64 * 1024];
                long total = 0;
                for (int n; (n = in.read(buf)) >= 0; ) {
                    total += n;
                    if (total > MOST_BYTES) return false;
                    out.write(buf, 0, n);
                }
            }
        }
        return true;
    }

    private String nameOf(Uri uri) {
        String name = null;
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) name = c.getString(0);
        } catch (RuntimeException e) {
            Log.w(TAG, "No name for " + uri, e);
        }
        return safeName(name != null ? name : uri.getLastPathSegment());
    }

    /** The name comes from another app: it must not lead out of the folder. */
    static String safeName(String name) {
        StringBuilder out = new StringBuilder();
        for (int i = 0; name != null && i < name.length(); ++i) {
            char c = name.charAt(i);
            out.append(c < ' ' || "/\\:*?\"<>|".indexOf(c) >= 0 ? '_' : c);
        }
        while (out.length() > 0 && out.charAt(0) == '.') out.deleteCharAt(0);
        String s = out.toString().trim();
        if (s.length() > 80) s = s.substring(s.length() - 80);  // the end: it has the kind of file
        return s.isEmpty() ? "game" : s;
    }

    // --- requests ---------------------------------------------------------------------------

    // As android.cpp has them.
    private static final int DONE = 0, NO_CONNECTION = 1, TIMED_OUT = 2, NOT_SECURE = 3, LOST = 4, STOPPED = 5;

    private static native boolean nativeHttpBegin(long handle, int status);
    private static native boolean nativeHttpData(long handle, byte[] data, int n);
    private static native boolean nativeHttpStopped(long handle);

    /**
     * One request, on the calling thread, which is one of the game's. Its answer goes to
     * nativeHttpBegin and nativeHttpData. HttpURLConnection follows redirects only within
     * https, so an answer is as secure as the address asked for.
     */
    public static int httpRequest(long handle, String url, byte[] post, String type, String agent, long from) {
        HttpURLConnection made;
        try {
            made = (HttpURLConnection) new URL(url).openConnection();
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "Request", e);
            return NO_CONNECTION;
        }
        final HttpURLConnection c = made;
        // A read can wait for many seconds: this ends it within moments of the game asking.
        final Thread watch = new Thread(() -> {
            try {
                while (!nativeHttpStopped(handle)) Thread.sleep(200);
                c.disconnect();
            } catch (InterruptedException done) {
                // the request is over
            } catch (RuntimeException e) {
                Log.w(TAG, "Stopping a request", e);
            }
        }, "request watch");
        watch.start();
        boolean answered = false;
        try {
            c.setConnectTimeout(15000);
            c.setReadTimeout(20000);
            c.setUseCaches(false);
            c.setRequestProperty("User-Agent", agent);
            if (post != null) {
                c.setDoOutput(true);
                c.setFixedLengthStreamingMode(post.length);
                c.setRequestProperty("Content-Type", type);
                try (OutputStream out = c.getOutputStream()) {
                    out.write(post);
                }
            } else {
                // A file, wanted byte for byte: Android would otherwise ask for it zipped.
                c.setRequestProperty("Accept-Encoding", "identity");
                if (from > 0) c.setRequestProperty("Range", "bytes=" + from + "-");
            }
            int status = c.getResponseCode();
            answered = true;
            if (!nativeHttpBegin(handle, status)) return STOPPED;
            try (InputStream in = status >= 400 ? c.getErrorStream() : c.getInputStream()) {
                byte[] buf = new byte[64 * 1024];
                long total = 0;
                for (int n; in != null && (n = in.read(buf)) >= 0; ) {
                    if (n > 0 && !nativeHttpData(handle, buf, n)) return STOPPED;
                    total += n;
                }
                // Cut short can look like the end. (-1: the server didn't say how long, or it came zipped.)
                long whole = c.getContentLengthLong();
                if (in != null && whole >= 0 && total < whole) return LOST;
            }
            return DONE;
        } catch (SocketTimeoutException e) {
            return TIMED_OUT;
        } catch (UnknownHostException | ConnectException | NoRouteToHostException e) {
            return NO_CONNECTION;
        } catch (SSLException e) {
            Log.w(TAG, "Request", e);
            return answered ? LOST : NOT_SECURE;
        } catch (IOException | RuntimeException e) {
            Log.w(TAG, "Request", e);
            return LOST;
        } finally {
            // `handle` is the game's again once this returns: the watch must be done with it.
            watch.interrupt();
            boolean interrupted = false;
            for (;;) {
                try {
                    watch.join();
                    break;
                } catch (InterruptedException e) {
                    interrupted = true;
                }
            }
            c.disconnect();
            if (interrupted) Thread.currentThread().interrupt();
        }
    }
}
