package bb10.passport;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.BatteryManager;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.FrameLayout;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

public final class MainActivity extends Activity implements SurfaceHolder.Callback, PhoneView.Listener {
    private static final int PICK = 1, ADD = 2, BAR = 3;
    private PhoneView phone; private FrameLayout screen; private SurfaceView display; private Splash splash; private Welcome intro; private SharedPreferences prefs;
    private File root; private int model, dw, dh; private static boolean started, importing; private volatile boolean cancel;

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b); root = new File(getFilesDir(), "bb10"); prefs = getSharedPreferences("phone", MODE_PRIVATE); getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        model = prefs.getInt("model", PhoneView.Q10); int[] size = PhoneView.size(this, model); dw = size[0]; dh = size[1]; Logo.fonts(root); phone = new PhoneView(this, prefs, this); screen = new FrameLayout(this); display = new SurfaceView(this); display.getHolder().addCallback(this); display.setOnTouchListener(this::onDisplay); screen.addView(display, new FrameLayout.LayoutParams(-1, -1)); screen.addView(splash = new Splash(), new FrameLayout.LayoutParams(-1, -1)); phone.addView(screen); FrameLayout all = new FrameLayout(this); all.addView(phone); int side = Math.round(44 * getResources().getDisplayMetrics().density); all.addView(new MenuButton(this, this::onLogo), new FrameLayout.LayoutParams(side, side, android.view.Gravity.BOTTOM | android.view.Gravity.END)); setContentView(all); hideBars();
        boolean ready = new File(root, "ready").exists(); if (!ready || !prefs.getBoolean("introduced", false)) introduce(); if (ready) boot();
    }
    @Override public void onWindowFocusChanged(boolean f) { super.onWindowFocusChanged(f); if (f) hideBars(); }
    private void hideBars() {
        if (android.os.Build.VERSION.SDK_INT >= 30) { getWindow().setDecorFitsSystemWindows(false); WindowInsetsController c = getWindow().getInsetsController(); if (c != null) { c.hide(WindowInsets.Type.systemBars()); c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE); } }
        else getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    // ---- the introduction, over the phone
    private void introduce() {
        if (intro != null) return; intro = new Welcome(this, prefs, new Welcome.Host() {
            @Override public void choose() { try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*").putExtra(android.provider.DocumentsContract.EXTRA_INITIAL_URI, Uri.parse("content://com.android.externalstorage.documents/document/primary%3ADownload")), PICK); } catch (RuntimeException e) { intro.failed("This phone has no file picker."); } }
            @Override public void cancelUnpack() { cancel = true; }
            @Override public void colour(int c) { phone.setColor(c); }
            @Override public void finish() { prefs.edit().putBoolean("introduced", true).apply(); phone.reload(); Welcome w = intro; intro = null; w.animate().alpha(0).scaleX(1.06f).scaleY(1.06f).setDuration(380).withEndAction(() -> ((ViewGroup)w.getParent()).removeView(w)); }
        }, new File(root, "ready").exists()); ((ViewGroup)phone.getParent()).addView(intro, new FrameLayout.LayoutParams(-1, -1)); if (importing) intro.unpacking(0, "");
    }
    /** What the display shows until BB10 does: the logo and a thin bar that fills in the time the last start took. */
    private final class Splash extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); private long since; Splash() { super(MainActivity.this); setClickable(true); setContentDescription("BlackBerry 10 is starting"); }
        void begin() { since = SystemClock.uptimeMillis(); invalidate(); }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(); c.drawColor(Color.BLACK); p.setColor(Color.WHITE); Logo.mark(c, w / 2, h * 0.45f, w * 0.3f, p); if (since == 0) return;
            float t = (SystemClock.uptimeMillis() - since) / (float)Math.max(4000, prefs.getLong("start", 15000)), done = t < 0.85f ? t : 1 - 0.15f * (float)Math.exp(-(t - 0.85f) / 0.15f), l = w * 0.32f, y = h * 0.72f, b = Math.max(2, w * 0.004f); p.setColor(0xFF2C3136); c.drawRect(l, y, w - l, y + b, p); p.setColor(Color.WHITE); c.drawRect(l, y, l + (w - 2 * l) * done, y + b, p); postInvalidateDelayed(33);
        }
    }
    @Override protected void onActivityResult(int rq, int rs, Intent d) { super.onActivityResult(rq, rs, d); if (rq == BAR && rs == RESULT_OK && d != null && d.getData() != null) Sideload.install(this, root, d.getData()); if (rq == ADD && rs == RESULT_OK && d != null) Import.copy(this, root, d); if (rq == PICK && rs == RESULT_OK && intro != null && !importing && d != null && d.getData() != null) unpack(d.getData()); }
    private void unpack(Uri u) {
        importing = true; cancel = false; intro.unpacking(0, ""); new Thread(() -> {
            String r; File tmp = new File(getFilesDir(), "bb10.new"); delete(tmp);
            try (ParcelFileDescriptor f = getContentResolver().openFileDescriptor(u, "r")) { r = f == null ? "The file cannot be opened." : Native.importImage(f.getFd(), tmp.getPath(), (pc, t) -> { runOnUiThread(() -> { if (intro != null && importing) intro.unpacking(pc, t); }); return !cancel; }); } catch (IOException | RuntimeException e) { r = "The file cannot be opened: " + e.getMessage(); }
            if (r.isEmpty()) { delete(root); if (!tmp.renameTo(root)) r = "The unpacked files could not be put in place."; } if (!r.isEmpty()) delete(tmp); String out = r; importing = false; runOnUiThread(() -> { if (out.isEmpty()) { if (intro != null) intro.unpacked(); phone.reload(); boot(); } else if (intro != null) intro.failed(cancel ? null : out + (out.startsWith("The image could not") ? "\n\nPerhaps the file is incomplete, or not a BlackBerry Passport autoloader." : "")); });
        }, "import").start();
    }
    private static void delete(File f) { if (!java.nio.file.Files.isSymbolicLink(f.toPath())) { File[] l = f.listFiles(); if (l != null) for (File x : l) delete(x); } f.delete(); }

    // ---- BB10
    private void boot() {
        splash.setVisibility(View.VISIBLE); splash.begin(); long from = SystemClock.uptimeMillis(); boolean first = !started;
        if (first) { started = true; try { drivers(); } catch (IOException e) { started = false; new AlertDialog.Builder(this).setMessage("The display drivers could not be written: " + e.getMessage()).setPositiveButton("Try again", (d, w) -> boot()).show(); return; } Sideload.restore(root); Native.start(root.getPath(), dw, dh, model != PhoneView.Q10); watchBattery(); watchNetwork(); }
        splash.postDelayed(new Runnable() { @Override public void run() { if (!Native.awake()) { splash.postDelayed(this, 100); return; } if (first) prefs.edit().putLong("start", SystemClock.uptimeMillis() - from).apply(); splash.animate().alpha(0).setDuration(350).withEndAction(() -> { splash.setVisibility(View.GONE); splash.setAlpha(1); }); } }, 100);
    }
    private void watchNetwork() {
        ConnectivityManager m = getSystemService(ConnectivityManager.class); if (m == null) return; if (m.getActiveNetwork() == null) Native.network(0);
        m.registerDefaultNetworkCallback(new ConnectivityManager.NetworkCallback() {
            private int last = -1;
            private void set(int k) { if (k != last) { last = k; Native.network(k); } }
            @Override public void onCapabilitiesChanged(Network n, NetworkCapabilities c) { set(c.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR) ? 2 : 1); }
            @Override public void onLost(Network n) { set(0); }
        });
    }
    private void watchBattery() {
        getApplicationContext().registerReceiver(new android.content.BroadcastReceiver() {
            private int last = -1;
            @Override public void onReceive(android.content.Context c, Intent i) {
                int level = i.getIntExtra(BatteryManager.EXTRA_LEVEL, 0) * 100 / Math.max(1, i.getIntExtra(BatteryManager.EXTRA_SCALE, 100)), s = i.getIntExtra(BatteryManager.EXTRA_STATUS, 0);
                int state = s == BatteryManager.BATTERY_STATUS_CHARGING ? 2 : i.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0) != 0 ? 1 : 0; if (level * 4 + state != last) { last = level * 4 + state; Native.battery(level, state); }
            }
        }, new android.content.IntentFilter(Intent.ACTION_BATTERY_CHANGED));
    }
    /** The small libraries that join BB10's window server to this phone's GPU come with the app and are refreshed at every start. */
    private void drivers() throws IOException {
        File d = new File(root, "gpu"); d.mkdirs(); byte[] b = new byte[65536]; String[] l = getAssets().list("gpu"); if (l == null) return;
        for (String n : l) try (InputStream i = getAssets().open("gpu/" + n); OutputStream o = new FileOutputStream(new File(d, n))) { for (int k; (k = i.read(b)) > 0; ) o.write(b, 0, k); }
    }
    @Override public void surfaceCreated(SurfaceHolder h) { h.setFixedSize(dw, dh); }
    @Override public void surfaceChanged(SurfaceHolder h, int f, int w, int hh) { if (w == dw && hh == dh) { Surface s = h.getSurface(); if (android.os.Build.VERSION.SDK_INT >= 30) s.setFrameRate(60, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT); Native.surface(s); } }
    @Override public void surfaceDestroyed(SurfaceHolder h) { Native.surface(null); }
    private boolean onDisplay(View v, MotionEvent e) {
        float s = (float)dw / v.getWidth(); int a = e.getActionMasked();
        if (a == MotionEvent.ACTION_MOVE) { for (int i = 0; i < e.getPointerCount(); i++) Native.touch(1, e.getPointerId(i), Math.round(e.getX(i) * s), Math.round(e.getY(i) * s)); return true; }
        if (a == MotionEvent.ACTION_CANCEL) { for (int i = 0; i < e.getPointerCount(); i++) Native.touch(2, e.getPointerId(i), Math.round(e.getX(i) * s), Math.round(e.getY(i) * s)); return true; }
        int i = e.getActionIndex(), id = e.getPointerId(i), y = Math.round(e.getY(i) * s); boolean down = a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN;
        int keys = Native.keyboard(); if (keys > 0 && y >= dh - keys) phone.buzz(down);     // the on-screen keyboard clicks like the other one
        Native.touch(down ? 0 : 2, id, Math.round(e.getX(i) * s), y); return true;
    }

    // ---- the logo opens the phone's settings
    @Override public void onLogo() {
        String[] colors = {"White", "Black"}, taps = {"Off", "Light", "Medium", "Strong"}, models = {"Q10 with keyboard", "Z10", "Full screen touch"};
        java.util.List<String> items = new java.util.ArrayList<>(); java.util.List<Runnable> acts = new java.util.ArrayList<>();
        items.add("Phone: " + models[model]); acts.add(() -> new AlertDialog.Builder(this).setTitle("Phone (BlackBerry 10 restarts)").setSingleChoiceItems(models, model, (x, m) -> { x.dismiss(); if (m != model) restart(m); }).show());
        if (model != PhoneView.TOUCH) { items.add("Body: " + colors[phone.color()]); acts.add(() -> new AlertDialog.Builder(this).setTitle("Body").setSingleChoiceItems(colors, phone.color(), (x, c) -> { phone.setColor(c); x.dismiss(); }).show()); }
        items.add("Key vibration: " + taps[phone.haptics()]); acts.add(() -> new AlertDialog.Builder(this).setTitle("Key vibration").setSingleChoiceItems(taps, phone.haptics(), (x, c) -> phone.setHaptics(c)).setPositiveButton("Done", null).show());
        if (new File(root, "ready").exists()) { items.add("Add files to BlackBerry 10"); acts.add(() -> { try { Import.choose(this, ADD); } catch (RuntimeException e) { new AlertDialog.Builder(this).setMessage("This phone has no file picker.").setPositiveButton("OK", null).show(); } }); }
        if (new File(root, "ready").exists()) { items.add("Sideload an app (.bar)"); acts.add(() -> { try { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"), BAR); } catch (RuntimeException e) { new AlertDialog.Builder(this).setMessage("This phone has no file picker.").setPositiveButton("OK", null).show(); } }); }
        items.add("Show the introduction"); acts.add(this::introduce);
        new AlertDialog.Builder(this).setTitle("Phone").setItems(items.toArray(new String[0]), (d, w) -> acts.get(w).run()).show();
    }
    /** BB10 takes its screen from the start, so another phone means starting the app again. */
    private void restart(int m) {
        prefs.edit().putInt("model", m).commit(); startActivity(Intent.makeRestartActivityTask(getComponentName())); Runtime.getRuntime().exit(0);
    }
    @Override public void onBackPressed() { if (intro != null && intro.back()) return; if (intro == null && model == PhoneView.TOUCH) onLogo(); else moveTaskToBack(true); }
}
