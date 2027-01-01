package bb10.passport;

import android.app.Activity;
import android.app.AlertDialog;
import android.net.Uri;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/** Installs a BlackBerry 10 app package (.bar): unpacks it into /apps and asks BB10 to list it (see step_launcher in boot.sh). */
final class Sideload {
    static void install(Activity a, File root, Uri from) {
        new Thread(() -> {
            String say; File tmp = new File(root, "rw/apps/.installing");
            try (InputStream in = a.getContentResolver().openInputStream(from)) {
                if (in == null) throw new IOException("the file cannot be read"); delete(tmp); say = unpack(root, in, tmp) + " is installed. Look for it on the last page of the home screen.";
            } catch (IOException | RuntimeException e) { say = "The app was not installed: " + e.getMessage(); }
            delete(tmp); String text = say; a.runOnUiThread(() -> { if (!a.isFinishing()) new AlertDialog.Builder(a).setMessage(text).setPositiveButton("OK", null).show(); });
        }, "sideload").start();
    }
    private static String unpack(File root, InputStream in, File tmp) throws IOException {
        String top = tmp.getCanonicalPath() + File.separator; long size = 0; byte[] b = new byte[1 << 16];
        try (ZipInputStream zip = new ZipInputStream(in)) {
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                File to = new File(tmp, e.getName()); if (!to.getCanonicalPath().startsWith(top)) { if (e.isDirectory()) continue; throw new IOException("it names a file outside itself"); }
                if (e.isDirectory()) continue; to.getParentFile().mkdirs();
                try (OutputStream out = new FileOutputStream(to)) { for (int n; (n = zip.read(b)) > 0; ) { out.write(b, 0, n); if ((size += n) > 2L << 30) throw new IOException("it is larger than 2 GB"); } }
            }
        }
        Map<String, String> m = manifest(new File(tmp, "META-INF/MANIFEST.MF"));
        String name = word(m.get("Package-Name")), id = word(m.get("Package-Id")), kind = m.getOrDefault("Entry-Point-Type", "").toLowerCase(java.util.Locale.ROOT);
        if (name == null || id == null || m.get("Entry-Point") == null) throw new IOException("this is not a BlackBerry 10 app package");
        if (kind.contains("android")) throw new IOException("it is an Android app packed as a .bar, and BlackBerry's Android runtime is not part of DroidBerry yet");
        String dir = name + "." + id.replace('-', '.'); if (new File(root, "user/apps/" + dir).exists()) throw new IOException("BlackBerry 10 already has this app");
        File apps = new File(root, "rw/apps"), at = new File(apps, dir); delete(at); if (!tmp.renameTo(at)) throw new IOException("the files could not be put in place");
        // A package built for development only starts on a BlackBerry that holds a debug token. There is none here to hold.
        File mf = new File(at, "META-INF/MANIFEST.MF"); String text = new String(Files.readAllBytes(mf.toPath()), StandardCharsets.UTF_8), open = text.replaceFirst("(?m)^Application-Development-Mode: true", "Application-Development-Mode: false");
        if (!open.equals(text)) try (OutputStream out = new FileOutputStream(mf)) { out.write(open.getBytes(StandardCharsets.UTF_8)); }
        return ask(root, at, size);
    }
    /** Leaves the two lines BB10's installer would write, one for its register and one for the home screen. */
    private static String ask(File root, File at, long size) throws IOException {
        Map<String, String> m = manifest(new File(at, "META-INF/MANIFEST.MF")); String dir = at.getName(), name = word(m.get("Package-Name")), id = word(m.get("Package-Id")), kind = m.getOrDefault("Entry-Point-Type", "").toLowerCase(java.util.Locale.ROOT);
        if (name == null || id == null) throw new IOException("its manifest cannot be read");
        String title = line(m.getOrDefault("Application-Name", name)).replace(',', ' '), icon = line(m.getOrDefault("Entry-Point-Icon", "native/icon.png")), turn = line(m.getOrDefault("Entry-Point-Orientation", "portrait"));
        String lines = dir + "::" + id + "," + line(m.getOrDefault("Package-Version", "1.0")) + ",,," + size + ",\n" + dir + "::" + icon + "," + title + ",,," + turn + ",,,,," + line(kind.isEmpty() ? "qnx/elf" : kind) + ",,,,1\n";
        File to = new File(root, "rw/var/sideload"); to.mkdirs(); File part = new File(to, ".new"); try (OutputStream out = new FileOutputStream(part)) { out.write(lines.getBytes(StandardCharsets.UTF_8)); }
        if (!part.renameTo(new File(to, dir + ".reg"))) throw new IOException("it could not be listed");
        return title;
    }
    /** Called before BB10 starts. BB10 writes its app lists to storage only now and then, so a restart can forget a new app:
     *  every sideloaded app, which is one the system did not come with, is listed again. */
    static void restore(File root) {
        File[] apps = new File(root, "rw/apps").listFiles(); if (apps == null) return;
        for (File at : apps) if (!at.getName().startsWith(".") && !new File(root, "user/apps/" + at.getName()).exists() && new File(at, "META-INF/MANIFEST.MF").isFile()) try { ask(root, at, 0); } catch (IOException | RuntimeException ignored) { }
    }
    /** The main part of a JAR-style manifest; a line that begins with a space continues the one before. */
    private static Map<String, String> manifest(File f) throws IOException {
        Map<String, String> m = new HashMap<>(); if (!f.isFile()) return m;
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(f), StandardCharsets.UTF_8))) {
            String key = null;
            for (String l; (l = r.readLine()) != null && !l.startsWith("Archive-Asset-Name:"); ) {
                if (l.startsWith(" ") && key != null) { m.put(key, m.get(key) + l.substring(1)); continue; }
                int c = l.indexOf(": "); key = c < 0 ? null : l.substring(0, c); if (key != null) m.putIfAbsent(key, l.substring(c + 2));
            }
        }
        return m;
    }
    private static String word(String s) { return s != null && s.matches("[A-Za-z0-9_][A-Za-z0-9._-]{0,120}") ? s : null; }
    private static String line(String s) { return s.replaceAll("\\p{Cntrl}", " ").trim(); }
    private static void delete(File f) { if (!Files.isSymbolicLink(f.toPath())) { File[] l = f.listFiles(); if (l != null) for (File x : l) delete(x); } f.delete(); }
    private Sideload() {}
}
