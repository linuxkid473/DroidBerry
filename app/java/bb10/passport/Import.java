package bb10.passport;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.LinkedHashSet;

/** Brings files from the phone into BB10's own folders, where File Manager, Pictures, Music and the rest find them. */
final class Import {
    static void choose(Activity a, int request) {
        a.startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true), request);
    }
    /** Copies what was picked and says where it went. root is the folder the unpacked system is in. */
    static void copy(Activity a, File root, Intent picked) {
        ArrayList<Uri> from = new ArrayList<>(); ClipData many = picked.getClipData();
        if (many != null) for (int i = 0; i < many.getItemCount(); i++) from.add(many.getItemAt(i).getUri()); else if (picked.getData() != null) from.add(picked.getData());
        if (from.isEmpty()) return;
        new Thread(() -> {
            int done = 0; boolean apk = false; String failed = null; LinkedHashSet<String> where = new LinkedHashSet<>();
            for (Uri u : from) {
                String name = name(a, u), type = a.getContentResolver().getType(u), folder = folder(type);
                File dir = new File(root, "rw/accounts/1000/shared/" + folder), to = free(dir, name), part = new File(dir, ".adding");
                try (InputStream in = a.getContentResolver().openInputStream(u)) {
                    if (in == null || !dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot be read");
                    try (OutputStream out = new FileOutputStream(part)) { byte[] b = new byte[1 << 16]; for (int n; (n = in.read(b)) > 0; ) out.write(b, 0, n); }
                    part.setReadable(true, false); part.setWritable(true, false); if (!part.renameTo(to)) throw new IOException("cannot be saved");
                    done++; where.add(Character.toUpperCase(folder.charAt(0)) + folder.substring(1)); apk |= name.toLowerCase().endsWith(".apk");
                } catch (IOException | RuntimeException e) { part.delete(); failed = name + ": " + e.getMessage(); }
            }
            String text = done == 0 ? "Nothing was added." : done + (done == 1 ? " file" : " files") + " added. Look in File Manager under " + String.join(", ", where) + ".";
            if (apk) text += "\n\nAndroid apps (APK) are only copied: DroidBerry leaves BlackBerry\u2019s Android runtime out when it unpacks the system, so they cannot be installed yet.";
            if (failed != null) text += "\n\n" + failed;
            String say = text; a.runOnUiThread(() -> { if (!a.isFinishing()) new AlertDialog.Builder(a).setMessage(say).setPositiveButton("OK", null).show(); });
        }, "add-files").start();
    }
    private static String folder(String type) {
        if (type == null) return "downloads"; if (type.startsWith("image/")) return "photos"; if (type.startsWith("audio/")) return "music"; if (type.startsWith("video/")) return "videos";
        return type.startsWith("text/") || type.equals("application/pdf") || type.contains("document") || type.contains("msword") || type.contains("ms-excel") || type.contains("ms-powerpoint") ? "documents" : "downloads";
    }
    /** The file's own name, made safe to use as one. */
    private static String name(Activity a, Uri u) {
        String n = null;
        try (Cursor c = a.getContentResolver().query(u, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) { if (c != null && c.moveToFirst()) n = c.getString(0); } catch (RuntimeException ignored) { }
        if (n == null) n = u.getLastPathSegment(); n = n == null ? "file" : n.replaceAll("[/\\\\\\p{Cntrl}]", "_").replaceFirst("^\\.+", "");
        return n.isEmpty() ? "file" : n.length() > 120 ? n.substring(n.length() - 120) : n;
    }
    private static File free(File dir, String name) {
        File f = new File(dir, name); int dot = name.lastIndexOf('.'); String stem = dot > 0 ? name.substring(0, dot) : name, end = dot > 0 ? name.substring(dot) : "";
        for (int i = 2; f.exists(); i++) f = new File(dir, stem + " (" + i + ")" + end);
        return f;
    }
    private Import() {}
}
