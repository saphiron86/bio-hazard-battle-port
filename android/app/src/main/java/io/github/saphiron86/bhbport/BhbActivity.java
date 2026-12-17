package io.github.saphiron86.bhbport;

import android.util.Log;

import org.libsdl.app.SDLActivity;

import java.io.InputStream;

// The app's activity: SDL's, which loads libSDL3.so and the port (libmain.so) and runs its
// main function (as the Castle of Illusion port's).
public class BhbActivity extends SDLActivity {
    private static final String TAG = "BHB";

    // Testing: arguments for the port's main, as on a desktop's command line, from the launch
    // intent (adb shell am start -n io.github.saphiron86.bhbport/.BhbActivity -e args
    // "--frames 600"). None when started normally.
    @Override
    protected String[] getArguments() {
        String args = getIntent() != null ? getIntent().getStringExtra("args") : null;
        return args == null || args.trim().isEmpty() ? new String[0] : args.trim().split("\\s+");
    }

    // The update check (update_check.cpp): GitHub's newest release, fetched once on a thread
    // of its own. Null until it has an answer; "" when it failed.
    private static volatile String sUpdateReply;

    public static void startUpdateCheck(String url, String agent) {
        new Thread(() -> {
            String reply = "";
            try {
                java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
                c.setConnectTimeout(10000);
                c.setReadTimeout(10000);
                c.setRequestProperty("User-Agent", agent);
                c.setRequestProperty("Accept", "application/vnd.github+json");
                if (c.getResponseCode() == 200) {
                    try (InputStream in = c.getInputStream()) {
                        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
                        byte[] buffer = new byte[8192];
                        for (int n; (n = in.read(buffer)) > 0 && out.size() < (1 << 20);)
                            out.write(buffer, 0, n);
                        reply = out.toString("UTF-8");
                    }
                }
                c.disconnect();
            } catch (Exception e) {
                Log.i(TAG, "Update check failed: " + e);
            }
            sUpdateReply = reply;
        }).start();
    }

    public static String updateCheckResult() { return sUpdateReply; }
}
