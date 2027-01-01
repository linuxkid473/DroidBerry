package bb10.passport;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.SparseArray;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import java.util.ArrayList;

/** The phone around the display: a Q10 with its square screen and fretted keyboard, a Z10, or nothing at all for plain full-screen touch.
 *  The display itself is a child that fills the opening. */
final class PhoneView extends ViewGroup {
    interface Listener { void onLogo(); }
    static final int WHITE = 0, BLACK = 1;
    static final int Q10 = 0, Z10 = 1, TOUCH = 2;
    private static final int BACKSPACE = 0xF008, ENTER = 0xF00D, LSHIFT = 0xF0E1, MOD_SHIFT = 1, HOLD = 420;

    private static final class Key {
        final String main, top; final int kind; final char low, alt, sym; final RectF box = new RectF(); boolean left;
        boolean down; long since;
        Key(int kind, String main, String top, char low, char alt, char sym) { this.kind = kind; this.main = main; this.top = top; this.low = low; this.alt = alt; this.sym = sym; }
    }
    private static final int LETTER = 0, SHIFT = 1, ALT = 2, SYM = 3, SPACE = 4, BACK = 5, RETURN = 6, ZERO = 7, MONEY = 8;
    private final ArrayList<Key[]> rows = new ArrayList<>();
    private final RectF body = new RectF(), glass = new RectF(), logo = new RectF();
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.SUBPIXEL_TEXT_FLAG);
    private final SparseArray<Key> held = new SparseArray<>();
    private final SparseArray<Boolean> bezel = new SparseArray<>();
    private final Vibrator vibrator; private final SharedPreferences prefs; private final Listener listener;
    private Bitmap art; private int color, haptics;
    private int shift, alt, sym;          // 0 off, 1 for the next key, 2 locked
    private float keyH, fretH;
    private int model, dw = 1440, dh = 1440;     // dw x dh: BB10's display

    PhoneView(Context c, SharedPreferences prefs, Listener l) {
        super(c); this.prefs = prefs; listener = l; vibrator = c.getSystemService(Vibrator.class); color = prefs.getInt("body", WHITE); haptics = prefs.getInt("haptics", 2);
        model(prefs.getInt("model", Q10)); setWillNotDraw(false); setMotionEventSplittingEnabled(true); setHapticFeedbackEnabled(true);
        rows.add(letters("QWERTYUIOP", "#123()_-+@", "~[]{}<>^=|"));
        Key[] a = letters("ASDFGHJKL", "*456/:;'\"", "\\\u20AC\u00A3\u00A5%\u00BF\u00A1`\u00B0"); rows.add(add(a, new Key(BACK, "", "", '\0', '\0', '\0'), false));
        Key[] z = letters("ZXCVBNM", "789?!,.", "\u00A9\u00AE\u2122\u2026\u2022&\u00B7"); z = add(z, new Key(ALT, "alt", "", '\0', '\0', '\0'), true); z = add(z, new Key(MONEY, "$", "", '$', '$', '\u20B9'), false); rows.add(add(z, new Key(RETURN, "", "", '\0', '\0', '\0'), false));
        rows.add(new Key[] {new Key(SHIFT, "", "", '\0', '\0', '\0'), new Key(ZERO, "0", "", '0', '0', '0'), new Key(SPACE, "", "", ' ', ' ', ' '), new Key(SYM, "sym", "", '\0', '\0', '\0'), new Key(SHIFT, "", "", '\0', '\0', '\0')});
        for (int r = 0; r < 3; r++) for (int i = 0; i < 10; i++) rows.get(r)[i].left = i < 5;
    }
    private static Key[] letters(String s, String alt, String sym) { Key[] k = new Key[s.length()]; for (int i = 0; i < k.length; i++) k[i] = new Key(LETTER, s.substring(i, i + 1), alt.substring(i, i + 1), Character.toLowerCase(s.charAt(i)), alt.charAt(i), sym.charAt(i)); return k; }
    private static Key[] add(Key[] a, Key k, boolean first) { Key[] b = new Key[a.length + 1]; System.arraycopy(a, 0, b, first ? 1 : 0, a.length); b[first ? 0 : a.length] = k; return b; }

    private void model(int m) { model = m; int[] s = size(getContext(), m); dw = s[0]; dh = s[1]; }
    /** BB10's display for a model: the Passport's own, or the Z10's. BB10's home screen only copes with screens BlackBerry made,
     *  so the plain touch mode is a Z10 screen too, as wide as this phone. */
    static int[] size(Context c, int model) { return model == Q10 ? new int[] {1440, 1440} : new int[] {768, 1280}; }
    private static int cutout(Context c) { android.view.DisplayCutout o = android.os.Build.VERSION.SDK_INT >= 29 ? c.getSystemService(android.hardware.display.DisplayManager.class).getDisplay(android.view.Display.DEFAULT_DISPLAY).getCutout() : null; return o == null ? 0 : o.getSafeInsetTop(); }
    void setColor(int c) { color = c; prefs.edit().putInt("body", c).apply(); art = null; invalidate(); }
    int color() { return color; }
    void setHaptics(int h) { haptics = h; prefs.edit().putInt("haptics", h).apply(); buzz(true); }
    int haptics() { return haptics; }

    // ---- layout: everything follows from the width, spare height goes to the keys
    @Override protected void onMeasure(int ws, int hs) {
        int w = MeasureSpec.getSize(ws), h = MeasureSpec.getSize(hs); setMeasuredDimension(w, h); place(w, h);
        int cw = MeasureSpec.makeMeasureSpec(Math.round(glass.width()), MeasureSpec.EXACTLY), ch = MeasureSpec.makeMeasureSpec(Math.round(glass.height()), MeasureSpec.EXACTLY); for (int i = 0; i < getChildCount(); i++) getChildAt(i).measure(cw, ch);
    }
    @Override protected void onLayout(boolean ch, int l, int t, int r, int b) { for (int i = 0; i < getChildCount(); i++) getChildAt(i).layout(Math.round(glass.left), Math.round(glass.top), Math.round(glass.left) + Math.round(glass.width()), Math.round(glass.top) + Math.round(glass.height())); }
    /** The Q10 as measured on photographs of a real one; every number is a share of the body's width. */
    private static final float TALL = 1.802f, SIDE = 0.066f, SCREEN = 0.285f, KEYS = 1.200f, PITCH = 0.1205f, FRET = 0.0195f, FIRST = 0.023f, KEY = 0.0954f;
    private static final float[] BOTTOM = {0.120f, 0.230f, 0.341f, 0.660f, 0.773f, 0.882f};
    private float X(float u) { return body.left + u * body.width(); }
    private float Y(float v) { return body.top + v * body.width(); }
    private void place(float w, float h) {
        if (model == Z10) { placeZ10(w, h); return; }
        if (model == TOUCH) { float top = plain ? 0 : cutout(getContext()), k = Math.min(w / dw, (h - top) / dh), x = (w - dw * k) / 2, y = top + (h - top - dh * k) / 2; body.set(0, 0, w, h); glass.set(x, y, x + dw * k, y + dh * k); logo.setEmpty(); art = null; return; }
        float bw = Math.min(w * 0.982f, h / TALL), x = (w - bw) / 2, y = (h - bw * TALL) / 2; body.set(x, y, x + bw, y + bw * TALL);
        glass.set(X(SIDE), Y(SCREEN), X(1 - SIDE), Y(SCREEN) + bw * (1 - 2 * SIDE)); fretH = bw * FRET; keyH = bw * (PITCH - FRET);
        float g = bw * 0.0016f, v = bw * 0.0012f; for (int r = 0; r < 3; r++) for (int i = 0; i < 10; i++) rows.get(r)[i].box.set(X(FIRST + i * KEY) + g, Y(KEYS + r * PITCH) + fretH + v, X(FIRST + (i + 1) * KEY) - g, Y(KEYS + (r + 1) * PITCH) - v);
        for (int i = 0; i < 5; i++) rows.get(3)[i].box.set(X(BOTTOM[i]) + g, Y(KEYS + 3 * PITCH) + fretH + v, X(BOTTOM[i + 1]) - g, Y(KEYS + 4 * PITCH - 0.005f));
        // the last row sits in a tray with round corners and a sagging edge
        float l = X(BOTTOM[0]), r = X(BOTTOM[5]), t = Y(KEYS + 3 * PITCH), b = Y(KEYS + 4 * PITCH - 0.018f), q = bw * 0.07f; tray.reset(); tray.moveTo(l, t); tray.lineTo(r, t); tray.cubicTo(r, t + q * 0.9f, r - q * 0.45f, b, r - q * 1.35f, b); tray.quadTo((l + r) / 2, b + bw * 0.026f, l + q * 1.35f, b); tray.cubicTo(l + q * 0.45f, b, l, t + q * 0.9f, l, t); tray.close();
        logo.set(x + bw * 0.2f, y, x + bw * 0.8f, glass.top); art = null;
    }
    private final Path tray = new Path();

    // ---- the Z10, measured on BlackBerry's own front views: every number is a share of the body's width
    private static final float ZTALL = 1.992f, ZSIDE = 0.072f, ZSCREEN = 0.278f;
    private void placeZ10(float w, float h) {
        float bw = Math.min(w * 0.985f, h / ZTALL), x = (w - bw) / 2, y = (h - bw * ZTALL) / 2; body.set(x, y, x + bw, y + bw * ZTALL);
        glass.set(X(ZSIDE), Y(ZSCREEN), X(1 - ZSIDE), Y(ZSCREEN) + bw * (1 - 2 * ZSIDE) * dh / dw); logo.set(X(0.2f), y, X(0.8f), Y(0.15f)); art = null;
    }
    /** Tight corners, rounder at the bottom than at the top. */
    private Path slab(float l, float t, float r, float b, float top, float bottom) {
        float w = body.width(); Path q = new Path(); q.addRoundRect(X(l), Y(t), X(r), Y(b), new float[] {w * top, w * top, w * top, w * top, w * bottom, w * bottom, w * bottom, w * bottom}, Path.Direction.CW); return q;
    }
    private void paintZ10(Canvas c) {
        float w = body.width(); if (!plain) c.drawColor(0xFF000000); p.setStyle(Paint.Style.FILL);
        // power on top, volume up, pause and volume down on the right
        p.setColor(mix(0xFFB9BCBF, 0xFF4A4C50)); c.drawRoundRect(X(0.68f), Y(-0.006f), X(0.80f), Y(0.02f), w * 0.004f, w * 0.004f, p);
        for (float[] v : new float[][] {{0.29f, 0.44f}, {0.455f, 0.55f}, {0.565f, 0.73f}}) { p.setShader(across(X(0.99f), X(1.008f), new int[] {mix(0xFF9A9DA0, 0xFF303134), mix(0xFFE4E5E6, 0xFF66686C), mix(0xFF85888B, 0xFF1C1D1F)}, null)); c.drawRoundRect(X(0.985f), Y(v[0]), X(1.0075f), Y(v[1]), w * 0.006f, w * 0.006f, p); p.setShader(null); }
        // the housing: matte end caps above and below the glass
        Path all = slab(0, 0, 1, ZTALL, 0.105f, 0.128f);
        fill(c, all, across(body.left, body.right, new int[] {mix(0xFFB4B5B7, 0xFF101011), mix(0xFFF3F3F3, 0xFF2A2A2C), mix(0xFFEDEDED, 0xFF232325), mix(0xFFEDEDED, 0xFF232325), mix(0xFFF3F3F3, 0xFF2A2A2C), mix(0xFFB4B5B7, 0xFF101011)}, new float[] {0, 0.02f, 0.06f, 0.94f, 0.98f, 1}));
        c.save(); c.clipPath(all); p.setShader(down(body.top, Y(0.128f), new int[] {mix(0x66FFFFFF, 0x33FFFFFF), 0}, null)); c.drawRect(body.left, body.top, body.right, Y(0.128f), p); p.setShader(down(Y(1.846f), body.bottom, new int[] {0, mix(0x22000000, 0x55000000)}, null)); c.drawRect(body.left, Y(1.846f), body.right, body.bottom, p); p.setShader(null);
        // the steel line between cap and glass, and the glass from side to side
        p.setColor(mix(0xFF9EA1A4, 0xFF3C3D40)); c.drawRect(body.left, Y(0.125f), body.right, Y(1.849f), p); p.setColor(0xFF121315); c.drawRect(body.left, Y(0.131f), body.right, Y(1.843f), p); c.restore();
        Path pane = slab(0.017f, 0.149f, 0.983f, 1.826f, 0.022f, 0.022f);
        fill(c, pane, down(Y(0.149f), Y(1.826f), new int[] {0xFF1A1B1E, 0xFF0A0A0C, 0xFF0C0C0E}, null)); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(1, w * 0.002f)); p.setColor(0x33FFFFFF); c.drawPath(pane, p); p.setStyle(Paint.Style.FILL);
        // a soft reflection down the left side of the glass
        c.save(); c.clipPath(pane); p.setShader(new LinearGradient(X(0), Y(0.149f), X(0.45f), Y(0.9f), new int[] {0x2EFFFFFF, 0x08FFFFFF, 0}, new float[] {0, 0.45f, 1}, Shader.TileMode.CLAMP)); c.drawRect(body, p); p.setShader(null); c.restore();
        // earpiece: a mesh slot with round upper corners, set into the top cap
        Path ear = slab(0.366f, 0.102f, 0.638f, 0.130f, 0.014f, 0.003f); fill(c, ear, down(Y(0.102f), Y(0.130f), new int[] {mix(0xFF77797C, 0xFF3A3B3E), mix(0xFF4A4C4F, 0xFF151618)}, null));
        c.save(); c.clipPath(ear); float d = w * 0.0062f; p.setColor(mix(0xFF2A2B2D, 0xFF000000)); for (int row = 0; row * d < w * 0.03f; row++) for (float x = X(0.366f) + (row % 2) * d / 2; x < X(0.638f); x += d) c.drawCircle(x, Y(0.104f) + row * d * 0.86f, d * 0.3f, p); c.restore();
        // sensor, front camera, message light
        p.setColor(0xFF1C1D20); c.drawRoundRect(X(0.46f), Y(0.203f), X(0.544f), Y(0.224f), w * 0.01f, w * 0.01f, p);
        float qx = X(0.696f), qy = Y(0.190f), qr = w * 0.024f; p.setColor(0xFF2A2C30); c.drawCircle(qx, qy, qr, p); p.setColor(0xFF07080A); c.drawCircle(qx, qy, qr * 0.72f, p); p.setShader(new RadialGradient(qx - qr * 0.1f, qy - qr * 0.12f, qr * 0.45f, new int[] {0xFF54628F, 0xFF151A2C, 0xFF07080A}, null, Shader.TileMode.CLAMP)); c.drawCircle(qx, qy, qr * 0.45f, p); p.setShader(null);
        p.setColor(0xFF191A1C); c.drawCircle(X(0.882f), Y(0.190f), w * 0.01f, p);
        p.setColor(0xFFB9BBBE); Logo.word(c, X(0.49f), Y(1.762f), w * 0.047f, p);
        p.setColor(0xFF000000); c.drawRect(glass, p);
        p.setColor(0xFF000000); c.drawRoundRect(X(0.48f), Y(1.836f), X(0.52f), Y(1.846f), w * 0.004f, w * 0.004f, p);       // microphone
    }
    /** A picture of the phone in either colour, for the introduction. */
    static Bitmap picture(Context c, SharedPreferences prefs, int width, int color, java.util.function.BiConsumer<Canvas, RectF> screen) {
        PhoneView v = new PhoneView(c, prefs, null); v.model(Q10); v.color = color; v.plain = true; int h = Math.round(width * TALL); v.place(width, h); Bitmap b = Bitmap.createBitmap(width, h, Bitmap.Config.ARGB_8888); Canvas k = new Canvas(b); v.paintPhone(k); k.save(); k.clipRect(v.glass); screen.accept(k, v.glass); k.restore(); return b;
    }
    private boolean plain;      // no black around the body

    // ---- drawing: the resting phone is painted once, only pressed keys are redrawn
    private int mix(int white, int black) { return color == WHITE ? white : black; }
    @Override protected void onDraw(Canvas c) {
        if (getWidth() == 0) return; if (art == null || art.getWidth() != getWidth() || art.getHeight() != getHeight()) { art = Bitmap.createBitmap(getWidth(), getHeight(), Bitmap.Config.ARGB_8888); if (model == Z10) paintZ10(new Canvas(art)); else if (model == TOUCH) art.eraseColor(0xFF000000); else paintPhone(new Canvas(art)); }
        c.drawBitmap(art, 0, 0, null);
        if (model == Q10) for (Key[] r : rows) for (Key k : r) if (k.down || lit(k) || sym > 0) paintKey(c, k);
    }
    private boolean lit(Key k) { return k.kind == SHIFT && shift > 0 || k.kind == ALT && alt > 0 || k.kind == SYM && sym > 0; }
    /** The body's outline, a little smaller by the given share of the width. */
    private Path outline(float in) {
        Path q = new Path(); float w = body.width(), sx = 1 - 2 * in, sy = (TALL - 2 * in) / TALL; float[][] a = {{0, 0.26f}, {0, 0.155f}, {0.068f, 0.069f}, {0.16f, 0.040f}, {0.25f, 0.012f}, {0.38f, 0}, {0.5f, 0}}, z = {{0.5f, TALL}, {0.37f, TALL}, {0.22f, 1.789f}, {0.12f, 1.747f}, {0.045f, 1.715f}, {0, 1.665f}, {0, 1.56f}};
        java.util.function.BiFunction<float[], Boolean, float[]> at = (u, m) -> new float[] {body.left + w * (in + (m ? 1 - u[0] : u[0]) * sx), body.top + w * (in + u[1] * sy)};
        float[] s = at.apply(a[0], false); q.moveTo(s[0], s[1]); for (int i = 1; i < 7; i += 3) bend(q, at.apply(a[i], false), at.apply(a[i + 1], false), at.apply(a[i + 2], false)); for (int i = 5; i > 0; i -= 3) bend(q, at.apply(a[i], true), at.apply(a[i - 1], true), at.apply(a[i - 2], true));
        s = at.apply(z[6], true); q.lineTo(s[0], s[1]); for (int i = 5; i > 0; i -= 3) bend(q, at.apply(z[i], true), at.apply(z[i - 1], true), at.apply(z[i - 2], true)); for (int i = 1; i < 7; i += 3) bend(q, at.apply(z[i], false), at.apply(z[i + 1], false), at.apply(z[i + 2], false)); q.close(); return q;
    }
    private static void bend(Path q, float[] a, float[] b, float[] c) { q.cubicTo(a[0], a[1], b[0], b[1], c[0], c[1]); }
    private static LinearGradient down(float t, float b, int[] c, float[] at) { return new LinearGradient(0, t, 0, b, c, at, Shader.TileMode.CLAMP); }
    private static LinearGradient across(float l, float r, int[] c, float[] at) { return new LinearGradient(l, 0, r, 0, c, at, Shader.TileMode.CLAMP); }
    private void fill(Canvas c, Path q, Shader s) { p.setStyle(Paint.Style.FILL); p.setColor(0xFF000000); p.setShader(s); c.drawPath(q, p); p.setShader(null); }

    private void paintPhone(Canvas c) {
        float w = body.width(), cx = body.centerX(); if (!plain) c.drawColor(0xFF000000); p.setStyle(Paint.Style.FILL);
        // volume keys on the right
        for (float[] v : new float[][] {{0.325f, 0.470f}, {0.492f, 0.582f}, {0.604f, 0.768f}}) { p.setShader(across(X(0.99f), X(1.009f), new int[] {mix(0xFF8B8E91, 0xFF3A3B3E), mix(0xFFD9DBDC, 0xFF55575B), mix(0xFF7C7F82, 0xFF1B1C1E)}, null)); c.drawRoundRect(X(0.99f), Y(v[0]), X(1.0085f), Y(v[1]), w * 0.005f, w * 0.005f, p); p.setShader(null); }
        // metal frame: a satin band that catches the light on its shoulders
        fill(c, outline(0), across(body.left, body.right, new int[] {mix(0xFF6F7275, 0xFF1C1D1F), mix(0xFFB9BBBD, 0xFF4A4C50), mix(0xFF9A9C9F, 0xFF2B2C2F), mix(0xFF9A9C9F, 0xFF26272A), mix(0xFFC4C6C8, 0xFF4A4C50), mix(0xFF6F7275, 0xFF18191B)}, new float[] {0, 0.011f, 0.03f, 0.97f, 0.988f, 1}));
        c.save(); c.clipPath(outline(0)); p.setShader(down(body.top, Y(0.16f), new int[] {mix(0xAAE6E8E9, 0x55A0A4AA), mix(0x00E6E8E9, 0x00A0A4AA)}, null)); c.drawRect(body.left, body.top, body.right, Y(0.16f), p); p.setShader(down(Y(1.66f), body.bottom, new int[] {0, mix(0x55505357, 0x66000000)}, null)); c.drawRect(body.left, Y(1.66f), body.right, body.bottom, p); p.setShader(null); c.restore();
        Path rim = outline(0.0035f); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(w * 0.003f); p.setColor(mix(0x66FFFFFF, 0x337F848C)); c.drawPath(rim, p);
        fill(c, outline(0.0225f), down(body.top, body.bottom, new int[] {mix(0xFF5C5F62, 0xFF000000), mix(0xFF7B7E81, 0xFF050506)}, null));
        // the face: glass above the keys, the same finish below them
        Path face = outline(0.0262f); fill(c, face, down(body.top, body.bottom, new int[] {mix(0xFFFBFBFB, 0xFF17181A), mix(0xFFF0F0F0, 0xFF0C0D0E), mix(0xFFE9E9E9, 0xFF090A0B), mix(0xFFF6F6F6, 0xFF121314), mix(0xFFDCDDDD, 0xFF060607)}, new float[] {0, 0.16f, 0.62f, 0.93f, 1}));
        c.save(); c.clipPath(face); p.setShader(new LinearGradient(X(0.5f), body.top, X(1), Y(0.9f), new int[] {mix(0x00FFFFFF, 0x00FFFFFF), mix(0x66FFFFFF, 0x12FFFFFF)}, null, Shader.TileMode.CLAMP)); Path shine = new Path(); shine.moveTo(X(0.42f), body.top); shine.lineTo(body.right, body.top); shine.lineTo(body.right, Y(1.12f)); shine.close(); c.drawPath(shine, p); p.setShader(null); c.restore();

        // light sensor, earpiece with its mesh, camera
        float ty = Y(0.119f), r = w * 0.0145f; p.setStyle(Paint.Style.FILL); p.setColor(mix(0xFF1B1A1A, 0xFF101013)); c.drawRoundRect(X(0.270f), ty - r, X(0.351f), ty + r, r, r, p); p.setColor(mix(0x30FFFFFF, 0x33401818)); c.drawCircle(X(0.292f), ty, r * 0.6f, p); c.drawCircle(X(0.328f), ty, r * 0.6f, p);
        RectF s = new RectF(X(0.382f), ty - r, X(0.618f), ty + r); p.setColor(mix(0xFF8D9092, 0xFF26272A)); c.drawRoundRect(s, r, r, p); s.inset(w * 0.0025f, w * 0.0025f); p.setColor(mix(0xFF515356, 0xFF050506)); c.drawRoundRect(s, r, r, p);
        Path hole = new Path(); hole.addRoundRect(s, r, r, Path.Direction.CW); c.save(); c.clipPath(hole); float d = w * 0.0058f; p.setColor(mix(0xFFB4B6B8, 0xFF3A3B3E)); for (int row = 0; row * d < s.height() + d; row++) for (float x = s.left + (row % 2) * d / 2; x < s.right + d; x += d) c.drawCircle(x, s.top + row * d * 0.86f, d * 0.3f, p); p.setShader(down(s.top, s.centerY(), new int[] {0x99000000, 0}, null)); c.drawRect(s, p); p.setShader(null); c.restore();
        float qx = X(0.707f), qr = w * 0.0225f; p.setColor(mix(0xFF3C3E42, 0xFF1E1F23)); c.drawCircle(qx, ty, qr, p); p.setColor(0xFF0B0C0F); c.drawCircle(qx, ty, qr * 0.82f, p); p.setShader(new RadialGradient(qx - qr * 0.12f, ty - qr * 0.15f, qr * 0.5f, new int[] {0xFF6F7FB4, 0xFF27304F, 0xFF0B0C12}, null, Shader.TileMode.CLAMP)); c.drawCircle(qx, ty, qr * 0.5f, p); p.setShader(null); p.setColor(0xCCDDE4FF); c.drawCircle(qx - qr * 0.14f, ty - qr * 0.18f, qr * 0.09f, p);
        p.setColor(mix(0xFF74777A, 0xFF9B9DA0)); Logo.word(c, cx, Y(0.2115f), w * 0.0365f, p);

        // display opening
        float e = w * 0.0022f; p.setColor(mix(0xFFB9BBBC, 0xFF000000)); c.drawRect(glass.left - e, glass.top - e, glass.right + e, glass.bottom + e, p); p.setColor(0xFF000000); c.drawRect(glass, p);

        // the keyboard: dark floor, tray of the last row, frets across the whole body
        float kt = Y(KEYS), kb = Y(KEYS + 3 * PITCH); p.setColor(mix(0xFF55585B, 0xFF000000)); c.drawRect(X(FIRST) - w * 0.001f, kt, X(FIRST + 10 * KEY) + w * 0.001f, kb + fretH * 0.5f, p); p.setColor(mix(0xFF6A6D70, 0xFF000000)); c.drawPath(tray, p); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(w * 0.003f); p.setColor(mix(0xFF8A8D90, 0xFF26272A)); c.drawPath(tray, p); p.setStyle(Paint.Style.FILL);
        for (Key[] row : rows) for (Key k : row) { boolean dn = k.down; k.down = false; paintKey(c, k); k.down = dn; }
        for (int i = 0; i < 4; i++) fret(c, Y(KEYS + i * PITCH));
    }
    private void fret(Canvas c, float t) {
        float w = body.width(), l = body.left + w * 0.001f, r = body.right - w * 0.001f, b = t + fretH; p.setColor(mix(0xFF4F5255, 0xFF000000)); c.drawRect(l, t - w * 0.002f, r, b + w * 0.003f, p);
        p.setShader(down(t, b, mix(0, 1) == 0 ? new int[] {0xFF8C8F92, 0xFFD6D8D9, 0xFFB4B6B8, 0xFF9B9EA0, 0xFF6C6F72} : new int[] {0xFFFFFFFF, 0xFFD9DADA, 0xFFC4C5C5, 0xFFB0B2B2, 0xFF6E7072}, new float[] {0, 0.2f, 0.45f, 0.82f, 1})); c.drawRect(l, t, r, b, p);
        // it wraps round the body's edges
        p.setShader(across(l, r, new int[] {mix(0x88404346, 0x55000000), mix(0x55FFFFFF, 0x99FFFFFF), 0x00FFFFFF, 0x00FFFFFF, mix(0x55FFFFFF, 0x99FFFFFF), mix(0x88404346, 0x55000000)}, new float[] {0, 0.012f, 0.026f, 0.974f, 0.988f, 1})); c.drawRect(l, t, r, b, p); p.setShader(null);
    }
    private void paintKey(Canvas c, Key k) {
        RectF b = new RectF(k.box); float h = keyH, w = b.width(), rad = h * 0.045f; boolean bottom = k.kind == SHIFT || k.kind == ZERO || k.kind == SPACE || k.kind == SYM; c.save(); if (bottom) c.clipPath(tray);
        p.setStyle(Paint.Style.FILL); p.setShader(down(b.top, b.bottom, k.down ? new int[] {mix(0xFFC2C3C4, 0xFF000000), mix(0xFFD5D6D6, 0xFF0B0C0D), mix(0xFFDEDEDE, 0xFF141517)} : new int[] {mix(0xFFE3E4E4, 0xFF1B1C1F), mix(0xFFF1F1F1, 0xFF0F1012), mix(0xFFFAFAFA, 0xFF0A0B0C)}, new float[] {0, 0.3f, 1})); c.drawRoundRect(b, rad, rad, p); p.setShader(null);
        Path clip = new Path(); clip.addRoundRect(b, rad, rad, Path.Direction.CW); c.clipPath(clip); boolean left = bottom ? b.centerX() < body.centerX() : k.left; float o = left ? 1 : -1, in = left ? b.left : b.right;
        if (k.kind != SPACE && k.kind != SYM) {
            // the sculpted ridge: it starts at the top and sweeps out to the lower corner, away from the thumb
            Path q = new Path(); float a = in + o * w * 0.68f, z = in + o * w * 0.985f; q.moveTo(a, b.top); q.cubicTo(a + o * w * 0.17f, b.top + h * 0.16f, z - o * w * 0.03f, b.top + h * 0.5f, z, b.bottom); q.lineTo(in + o * w, b.bottom); q.lineTo(in + o * w, b.top); q.close();
            p.setShader(new LinearGradient(in + o * w * 0.72f, b.bottom, in + o * w, b.top, new int[] {mix(0xFFC9CBCC, 0xFF050506), mix(0xFFDFE0E1, 0xFF17181B), mix(0xFFF6F6F6, 0xFF2C2E32)}, null, Shader.TileMode.CLAMP)); if (!k.down) c.drawPath(q, p); p.setShader(null);
            Path edge = new Path(); edge.moveTo(a, b.top); edge.cubicTo(a + o * w * 0.17f, b.top + h * 0.16f, z - o * w * 0.03f, b.top + h * 0.5f, z, b.bottom); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(w * 0.05f); p.setColor(mix(0x22000000, 0x66000000)); c.drawPath(edge, p); p.setStrokeWidth(Math.max(1, w * 0.012f)); p.setColor(mix(0xCCFFFFFF, k.down ? 0x22A9B0BA : 0x55A9B0BA)); c.drawPath(edge, p); p.setStyle(Paint.Style.FILL);
        } else { p.setShader(down(b.bottom - h * 0.42f, b.bottom - h * 0.1f, new int[] {0, mix(0x1A000000, 0x2EC8CDD4), 0}, null)); c.drawRect(b, p); p.setShader(null); }
        // light on the upper edge, shade along the lower one
        p.setColor(mix(0xB3FFFFFF, 0x24FFFFFF)); c.drawRect(b.left, b.top, b.right, b.top + h * 0.016f, p); p.setColor(mix(0x33000000, 0x1AFFFFFF)); c.drawRect(b.left, b.bottom - h * 0.02f, b.right, b.bottom, p); c.restore(); legend(c, k, b, h);
    }
    private void legend(Canvas c, Key k, RectF b, float h) {
        int ink = mix(0xFF37393C, 0xFFDEDFDF), soft = mix(0xFF45474B, 0xFFD2D3D3); boolean on = lit(k); if (on) ink = 0xFF1E88FF; float x = b.centerX(), y = b.top + h * (k.kind == SHIFT || k.kind == SPACE || k.kind == SYM ? 0.44f : 0.5f), w = b.width(); if (k.kind == SHIFT) x += w * (k == rows.get(3)[0] ? 0.03f : -0.03f); if (k.kind == BACK || k.kind == RETURN) { x += w * 0.05f; y += h * 0.14f; } text.setTypeface(Logo.keyFace()); text.setTextAlign(Paint.Align.CENTER);
        p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(2, h * 0.032f)); p.setStrokeJoin(Paint.Join.ROUND); p.setStrokeCap(Paint.Cap.ROUND); p.setColor(ink); float u = h * 0.17f; Path q = new Path();
        switch (k.kind) {
            case LETTER: {
                float o = k.left ? 1 : -1; if (sym > 0) { text.setColor(0xFF1E9BE8); text.setTextSize(h * 0.5f); c.drawText(String.valueOf(k.sym), x, y + h * 0.17f, text); break; }
                text.setColor(ink); text.setTextSize(h * 0.48f); c.drawText(k.main, x - o * w * (k.left ? 0.05f : -0.04f), b.top + h * 0.845f, text); text.setColor(alt > 0 ? 0xFF1E9BE8 : soft); {
                    // on the real keys quotes lean, and low marks sit higher than on paper
                    char t = k.top.charAt(0); float lift = t == '_' ? 0.13f : t == '.' ? 0.12f : t == ',' ? 0.07f : 0; text.setTextSize(h * (t == '*' ? 0.46f : 0.36f)); if (t == '\'' || t == '"') text.setTextSkewX(-0.25f); c.drawText(k.top, x - o * w * (t == '_' ? 0.16f : 0.24f), b.top + h * (0.38f + (t == '*' ? 0.06f : 0) - lift), text); text.setTextSkewX(0); break; } }
            case MONEY: text.setColor(ink); text.setTextSize(h * 0.46f); c.drawText(sym > 0 ? String.valueOf(k.sym) : k.main, x + w * 0.04f, b.top + h * 0.86f, text); { float v = h * 0.075f, sx = x + w * 0.12f, sy = b.top + h * 0.24f; p.setColor(soft); p.setStrokeWidth(Math.max(1.5f, h * 0.026f)); q.moveTo(sx - v * 1.5f, sy - v * 0.6f); q.lineTo(sx - v * 0.8f, sy - v * 0.6f); q.lineTo(sx, sy - v * 1.5f); q.lineTo(sx, sy + v * 1.5f); q.lineTo(sx - v * 0.8f, sy + v * 0.6f); q.lineTo(sx - v * 1.5f, sy + v * 0.6f); q.close(); c.drawPath(q, p); c.drawArc(sx - v * 0.8f, sy - v, sx + v, sy + v, -50, 100, false, p); c.drawArc(sx - v * 0.8f, sy - v * 1.8f, sx + v * 2f, sy + v * 1.8f, -50, 100, false, p); } break;
            case ALT: case SYM: text.setColor(ink); text.setTextSize(h * 0.36f); c.drawText(k.main, k.kind == ALT ? x - w * 0.07f : x + w * 0.04f, y + h * (k.kind == ALT ? 0.1f : 0.06f), text); break;
            case ZERO: text.setColor(ink); text.setTextSize(h * 0.38f); c.drawText("0", x - w * 0.27f, b.top + h * 0.40f, text); p.setStyle(Paint.Style.FILL); p.setColor(soft); { float mx = x + w * 0.09f, my = b.top + h * 0.56f, v = h * 0.062f; c.drawRoundRect(mx - v, my - v * 2.4f, mx + v, my + v * 1.1f, v, v, p); p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(Math.max(1.5f, h * 0.026f)); c.drawArc(mx - v * 1.8f, my - v * 1.9f, mx + v * 1.8f, my + v * 2f, 8, 164, false, p); c.drawLine(mx, my + v * 2f, mx, my + v * 3.1f, p); c.drawLine(mx - v * 1.2f, my + v * 3.1f, mx + v * 1.2f, my + v * 3.1f, p); } break;
            case SPACE: q.moveTo(x - w * 0.17f, y - u * 0.1f); q.lineTo(x - w * 0.17f, y + u * 0.55f); q.lineTo(x + w * 0.17f, y + u * 0.55f); q.lineTo(x + w * 0.17f, y - u * 0.1f); c.drawPath(q, p); break;
            case SHIFT: q.moveTo(x, y - u * 1.05f); q.lineTo(x + u, y + u * 0.05f); q.lineTo(x + u * 0.45f, y + u * 0.05f); q.lineTo(x + u * 0.45f, y + u); q.lineTo(x - u * 0.45f, y + u); q.lineTo(x - u * 0.45f, y + u * 0.05f); q.lineTo(x - u, y + u * 0.05f); q.close(); if (shift == 2) { p.setStyle(Paint.Style.FILL_AND_STROKE); } c.drawPath(q, p); break;
            case BACK: { float v = h * 0.13f; q.moveTo(x - v * 1.7f, y); q.lineTo(x - v * 0.7f, y - v); q.lineTo(x + v * 1.4f, y - v); q.lineTo(x + v * 1.4f, y + v); q.lineTo(x - v * 0.7f, y + v); q.close(); c.drawPath(q, p); float d = v * 0.45f, m = x + v * 0.3f; c.drawLine(m - d, y - d, m + d, y + d, p); c.drawLine(m - d, y + d, m + d, y - d, p); break; }
            case RETURN: { float v = h * 0.15f; q.moveTo(x + v * 1.2f, y - v); q.lineTo(x + v * 1.2f, y + v * 0.4f); q.lineTo(x - v * 1.1f, y + v * 0.4f); q.moveTo(x - v * 0.4f, y - v * 0.3f); q.lineTo(x - v * 1.1f, y + v * 0.4f); q.lineTo(x - v * 0.4f, y + v * 1.1f); c.drawPath(q, p); break; }
        }
        p.setStyle(Paint.Style.FILL);
    }

    // ---- touch: keys, the logo, and the bezel under the display where BB10's swipe up begins
    private Key keyAt(float x, float y) { Key best = null; float d = keyH * 0.35f; for (Key[] r : rows) for (Key k : r) { float dx = Math.max(0, Math.max(k.box.left - x, x - k.box.right)), dy = Math.max(0, Math.max(k.box.top - y, y - k.box.bottom)), e = Math.max(dx, dy); if (e < d) { d = e; best = k; } } return best; }
    private void pass(int ev, int id, float x, float y) { float s = dw / glass.width(); Native.touch(ev, id, Math.round((x - glass.left) * s), Math.min(dh + 199, Math.round((y - glass.top) * s))); }      // BB10 watches a strip of 200 rows below the display
    @Override public boolean onInterceptTouchEvent(MotionEvent e) { return false; }
    @Override public boolean onTouchEvent(MotionEvent e) {
        int a = e.getActionMasked(), i = e.getActionIndex(), id = e.getPointerId(i); float x = e.getX(i), y = e.getY(i);
        switch (a) {
            case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: {
                if (model != Q10) { if (logo.contains(x, y)) { buzz(true); listener.onLogo(); } else { bezel.put(id, true); pass(0, id, x, y); } }
                else if (y >= rows.get(0)[0].box.top) { Key k = keyAt(x, y); if (k != null) { held.put(id, k); press(k, e.getEventTime()); } }
                else if (y > glass.bottom - 1 || y > glass.top - body.width() * 0.05f && y <= glass.top) { bezel.put(id, true); pass(0, id, x, y); }
                else if (logo.contains(x, y)) { buzz(true); listener.onLogo(); } return true; }
            case MotionEvent.ACTION_MOVE: for (int n = 0; n < e.getPointerCount(); n++) if (bezel.get(e.getPointerId(n)) != null) pass(1, e.getPointerId(n), e.getX(n), e.getY(n)); return true;
            case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: { Key k = held.get(id); if (k != null) { held.remove(id); release(k); } if (bezel.get(id) != null) { bezel.remove(id); pass(2, id, x, y); } return true; }
            case MotionEvent.ACTION_CANCEL: for (int n = 0; n < held.size(); n++) release(held.valueAt(n)); held.clear(); for (int n = 0; n < bezel.size(); n++) pass(2, bezel.keyAt(n), x, y); bezel.clear(); return true;
        }
        return true;
    }
    /** One key click at the given strength, to try it out. */
    static void click(Context c, int strength) { Vibrator v = c.getSystemService(Vibrator.class); if (strength > 0 && v != null && v.hasVibrator()) try { v.vibrate(VibrationEffect.createPredefined(strength == 3 ? VibrationEffect.EFFECT_HEAVY_CLICK : strength == 2 ? VibrationEffect.EFFECT_CLICK : VibrationEffect.EFFECT_TICK)); } catch (RuntimeException ignored) { } }
    void reload() { model(prefs.getInt("model", Q10)); color = prefs.getInt("body", WHITE); haptics = prefs.getInt("haptics", 2); art = null; invalidate(); }
    void buzz(boolean down) {
        if (haptics == 0) return; if (!down && haptics < 2) return;
        if (vibrator != null && vibrator.hasVibrator()) { int fx = down ? haptics == 3 ? VibrationEffect.EFFECT_HEAVY_CLICK : haptics == 2 ? VibrationEffect.EFFECT_CLICK : VibrationEffect.EFFECT_TICK : VibrationEffect.EFFECT_TICK; try { vibrator.vibrate(VibrationEffect.createPredefined(fx)); return; } catch (RuntimeException ignored) { } }
        performHapticFeedback(down ? HapticFeedbackConstants.KEYBOARD_PRESS : HapticFeedbackConstants.KEYBOARD_RELEASE, HapticFeedbackConstants.FLAG_IGNORE_GLOBAL_SETTING);
    }
    private long shiftAt, altAt;
    private int sent(Key k) { return k.kind == BACK ? BACKSPACE : k.kind == RETURN ? ENTER : sym > 0 && k.kind == LETTER || sym > 0 && k.kind == MONEY ? k.sym : alt > 0 ? k.alt : shift > 0 ? Character.toUpperCase(k.low) : k.low; }
    private void press(Key k, long when) {
        k.down = true; k.since = when; buzz(true); invalidate();
        switch (k.kind) {
            case SHIFT: { long d = when - shiftAt; shiftAt = when; shift = shift == 2 ? 0 : shift == 1 ? d < 350 ? 2 : 0 : 1; Native.key(LSHIFT, LSHIFT, 0, true, false); return; }
            case ALT: { long d = when - altAt; altAt = when; alt = alt == 2 ? 0 : alt == 1 ? d < 350 ? 2 : 0 : 1; return; }
            case SYM: sym = sym > 0 ? 0 : 1; return;
            default: { int s = sent(k), cap = k.low != 0 ? k.low : s; int mods = shift > 0 && alt == 0 && sym == 0 ? MOD_SHIFT : 0; Native.key(s, alt > 0 || sym > 0 ? s : cap, mods, true, false); live.put(k, new int[] {s, mods}); if (shift == 1) shift = 0; if (alt == 1) alt = 0; if (sym == 1 && k.kind != BACK) sym = 0; postDelayed(new Hold(k, when), HOLD); }
        }
    }
    private final java.util.IdentityHashMap<Key, int[]> live = new java.util.IdentityHashMap<>();
    /** Holding a letter turns it into a capital, holding backspace, space or return repeats. */
    private final class Hold implements Runnable {
        final Key k; final long when; Hold(Key k, long when) { this.k = k; this.when = when; }
        @Override public void run() {
            int[] s = live.get(k); if (!k.down || k.since != when || s == null) return;
            if (k.kind == LETTER) { if (Character.isLowerCase(s[0])) { Native.key(s[0], k.low, s[1], false, false); tap(BACKSPACE); int up = Character.toUpperCase(s[0]); Native.key(up, k.low, MOD_SHIFT, true, false); live.put(k, new int[] {up, MOD_SHIFT}); buzz(true); } return; }
            Native.key(s[0], s[0], s[1], true, true); postDelayed(this, 55);
        }
    }
    private static void tap(int s) { Native.key(s, s, 0, true, false); Native.key(s, s, 0, false, false); }
    private void release(Key k) { k.down = false; buzz(false); invalidate(); if (k.kind == SHIFT) { Native.key(LSHIFT, LSHIFT, 0, false, false); return; } int[] s = live.remove(k); if (s != null) Native.key(s[0], k.low != 0 && s[0] == Character.toUpperCase(k.low) || s[0] == k.low ? k.low : s[0], s[1], false, false); }
}
