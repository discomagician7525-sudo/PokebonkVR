package local.pokebonkvr;

import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageInstaller;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;

import org.json.JSONObject;

/**
 * "Check for updates": reads version.json from the app's download site, and if it names a newer build, downloads the APK,
 * checks its SHA-256 against the one in version.json and hands it to Android's installer. Android only accepts the update
 * if it is signed with the same key as the installed app, so a wrong file can never replace the app.
 */
final class Updater {
    private Updater() {}

    /** Where the latest version is published (a folder; version.json and the APK sit inside it). */
    static final String SITE = "https://pokebonkvr.pages.dev/";
    static final String INSTALL_STATUS = "app.pokebonkvr.INSTALL_STATUS";

    static final class Info {
        long code;
        String name, apk, sha256;
    }

    /** The newest published version. */
    static Info fetch() throws IOException {
        HttpURLConnection c = open(SITE + "version.json?t=" + System.currentTimeMillis());
        try {
            if (c.getResponseCode() != 200) {
                throw new IOException("the update site answered " + c.getResponseCode());
            }
            byte[] body;
            try (InputStream in = c.getInputStream()) {
                body = read(in, 20_000);
            }
            JSONObject j = new JSONObject(new String(body, StandardCharsets.UTF_8));
            Info i = new Info();
            i.code = j.getLong("versionCode");
            i.name = j.getString("versionName");
            i.apk = j.getString("apk");
            i.sha256 = j.getString("sha256").toLowerCase();
            if (!i.sha256.matches("[0-9a-f]{64}") || !i.apk.matches("[A-Za-z0-9._-]+\\.apk")) {
                throw new IOException("the update description is not valid");
            }
            return i;
        } catch (org.json.JSONException e) {
            throw new IOException("the update description is not valid");
        } finally {
            c.disconnect();
        }
    }

    /** Downloads the APK into the app's cache and checks it. */
    static File download(Context context, Info info) throws IOException {
        File target = new File(context.getCacheDir(), "update.apk");
        HttpURLConnection c = open(SITE + info.apk);
        try {
            if (c.getResponseCode() != 200) {
                throw new IOException("the download answered " + c.getResponseCode());
            }
            try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(target)) {
                byte[] buffer = new byte[1 << 16];
                long total = 0;
                int n;
                while ((n = in.read(buffer)) > 0) {
                    total += n;
                    if (total > 80_000_000L) {
                        throw new IOException("the download is bigger than expected");
                    }
                    out.write(buffer, 0, n);
                }
            }
        } finally {
            c.disconnect();
        }
        if (!sha256(target).equals(info.sha256)) {
            target.delete();
            throw new IOException("the download was damaged");
        }
        return target;
    }

    /** Hands the APK to Android's installer; the result comes back as a broadcast (see VrActivity). */
    static void install(Context context, File apk) throws IOException {
        PackageInstaller installer = context.getPackageManager().getPackageInstaller();
        PackageInstaller.SessionParams params = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
        params.setAppPackageName(context.getPackageName());
        int id = installer.createSession(params);
        boolean committed = false;
        try (PackageInstaller.Session session = installer.openSession(id)) {
            try (InputStream in = new FileInputStream(apk); OutputStream out = session.openWrite("app.apk", 0, apk.length())) {
                byte[] buffer = new byte[1 << 16];
                int n;
                while ((n = in.read(buffer)) > 0) {
                    out.write(buffer, 0, n);
                }
                session.fsync(out);
            }
            Intent report = new Intent(INSTALL_STATUS).setPackage(context.getPackageName());
            session.commit(PendingIntent.getBroadcast(context, id, report, PendingIntent.FLAG_UPDATE_CURRENT | PendingIntent.FLAG_MUTABLE)
                    .getIntentSender());
            committed = true;
        } finally {
            if (!committed) {
                installer.abandonSession(id);
            }
        }
    }

    private static HttpURLConnection open(String url) throws IOException {
        if (!url.startsWith("https://")) {
            throw new IOException("updates are only fetched over https");
        }
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(10_000);
        c.setReadTimeout(30_000);
        c.setUseCaches(false);
        return c;
    }

    private static byte[] read(InputStream in, int limit) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        byte[] buffer = new byte[4096];
        int n;
        while ((n = in.read(buffer)) > 0) {
            if (out.size() + n > limit) {
                throw new IOException("the reply is bigger than expected");
            }
            out.write(buffer, 0, n);
        }
        return out.toByteArray();
    }

    private static String sha256(File file) throws IOException {
        MessageDigest digest;
        try {
            digest = MessageDigest.getInstance("SHA-256");
        } catch (NoSuchAlgorithmException e) {
            throw new IllegalStateException(e);
        }
        try (InputStream in = new FileInputStream(file)) {
            byte[] buffer = new byte[1 << 16];
            int n;
            while ((n = in.read(buffer)) > 0) {
                digest.update(buffer, 0, n);
            }
        }
        StringBuilder hex = new StringBuilder();
        for (byte b : digest.digest()) {
            hex.append(String.format("%02x", b & 0xff));
        }
        return hex.toString();
    }
}
