package bb10.passport;

import android.animation.ValueAnimator;
import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.os.SystemClock;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.View;
import android.view.accessibility.AccessibilityEvent;
import android.view.animation.DecelerateInterpolator;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/** The introduction, in the manner of a BlackBerry 10 phone's first start: colour, software, gestures, keyboard. The software is unpacked while the rest is shown. */
final class Welcome extends FrameLayout {
    interface Host { void choose(); void cancelUnpack(); void colour(int c); void finish(); }
    static final int HELLO = 0, COLOUR = 1, SOFTWARE = 2, GESTURES = 3, KEYS = 4, READY = 5;
    private static final int CYAN = 0xFF00A8DF, SOFT = 0xFFB4C0CA;
    private static final String[] HELLOS = {"Hello", "Bonjour", "Hola", "Hallo", "Ciao", "Ol\u00E1", "\u0928\u092E\u0938\u094D\u0924\u0947", "\u4F60\u597D", "\u3053\u3093\u306B\u3061\u306F"};
    private static final String[][] MOVES = {{"Go home", "Swipe up from below the display. The app stays open as a small tile."}, {"Peek at the Hub", "Swipe up, then right without letting go. All your messages are there."}, {"Quick settings", "On the home screen, swipe down from above the display."}, {"Get around", "Swipe left and right: Hub, open apps, all apps."}};

    private final Activity a; private final SharedPreferences prefs; private final Host host; private final boolean still = !ValueAnimator.areAnimatorsEnabled();
    private final LinearLayout bar; private final TextView back, next, title; private final FrameLayout pages; private final Dots dots; private final Strip strip;
    private int page = -1, percent; private String doing = "", problem; private boolean ready, busy; private int move; private long pageAt, moveAt;
    private Bitmap[] phones; private TextView head, body, action; private Art art;

    Welcome(Activity a, SharedPreferences prefs, Host h, boolean ready) {
        super(a); this.a = a; this.prefs = prefs; host = h; this.ready = ready; setClickable(true); addView(new Waves(), new LayoutParams(-1, -1)); LinearLayout l = new LinearLayout(a); l.setOrientation(LinearLayout.VERTICAL); addView(l, new LayoutParams(-1, -1));
        bar = new LinearLayout(a); bar.setGravity(Gravity.CENTER_VERTICAL); bar.setPadding(dp(10), 0, dp(10), 0); GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[] {0xE62D3338, 0xE6171B1F}); bar.setBackground(g);
        back = button("Back", false); next = button("Next", true); title = text(19, Color.WHITE, false); title.setAccessibilityHeading(true); bar.addView(back, new LinearLayout.LayoutParams(dp(82), dp(40))); bar.addView(title, new LinearLayout.LayoutParams(0, -2, 1)); bar.addView(next, new LinearLayout.LayoutParams(dp(82), dp(40))); l.addView(bar, new LinearLayout.LayoutParams(-1, dp(58))); l.addView(strip = new Strip(), new LinearLayout.LayoutParams(-1, dp(3)));
        pages = new FrameLayout(a); l.addView(pages, new LinearLayout.LayoutParams(-1, 0, 1)); l.addView(dots = new Dots(), new LinearLayout.LayoutParams(-1, dp(38)));
        back.setOnClickListener(v -> back()); next.setOnClickListener(v -> go(page + 1));
        setOnApplyWindowInsetsListener((v, in) -> { int t = 0, b = 0; if (in.getDisplayCutout() != null) { t = in.getDisplayCutout().getSafeInsetTop(); b = in.getDisplayCutout().getSafeInsetBottom(); } l.setPadding(0, t, 0, b); return in; });
        go(HELLO);
    }
    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }
    private TextView text(float size, int color, boolean light) { TextView t = new TextView(a); t.setTextSize(size); t.setTextColor(color); t.setGravity(Gravity.CENTER); t.setTypeface(light ? Logo.light() : Logo.text()); return t; }
    private GradientDrawable face(int top, int bottom, int edge) { GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[] {top, bottom}); g.setCornerRadius(dp(5)); g.setStroke(Math.max(1, dp(1)), edge); return g; }
    /** A BlackBerry 10 button: dark or blue, a thin light edge, bright cyan while pressed. */
    private TextView button(String s, boolean blue) {
        TextView t = text(16, Color.WHITE, false); t.setText(s); t.setFocusable(true); StateListDrawable d = new StateListDrawable(); d.addState(new int[] {-android.R.attr.state_enabled}, face(0xFF24282B, 0xFF1C1F22, 0xFF3A3F44)); d.addState(new int[] {android.R.attr.state_pressed}, face(0xFF33C4F2, 0xFF00A8DF, 0xFF8EE0FA)); d.addState(new int[] {android.R.attr.state_focused}, blue ? face(0xFF1AA7DC, 0xFF0077AE, Color.WHITE) : face(0xFF4A5157, 0xFF2B3035, Color.WHITE)); d.addState(new int[] {}, blue ? face(0xFF1AA7DC, 0xFF0077AE, 0xFF5CC8EE) : face(0xFF4A5157, 0xFF2B3035, 0xFF6B737A)); t.setBackground(d);
        t.setTextColor(new android.content.res.ColorStateList(new int[][] {{-android.R.attr.state_enabled}, {}}, new int[] {0xFF7C848B, Color.WHITE})); t.setAccessibilityDelegate(new AccessibilityDelegate() { @Override public void onInitializeAccessibilityNodeInfo(View v, android.view.accessibility.AccessibilityNodeInfo i) { super.onInitializeAccessibilityNodeInfo(v, i); i.setClassName("android.widget.Button"); } }); return t;
    }

    // ---- moving between the pages
    /** The back key; false on the first page. */
    boolean back() { if (page <= HELLO) return false; go(page - 1); return true; }
    void go(int to) {
        if (to < HELLO || to > READY || to == page) return; if (to > SOFTWARE && !ready && !busy) to = SOFTWARE; if (to == page) return;
        boolean forward = to > page; page = to; pageAt = moveAt = SystemClock.uptimeMillis(); move = 0; View old = pages.getChildCount() > 0 ? pages.getChildAt(pages.getChildCount() - 1) : null; View now = make(to); pages.addView(now, new LayoutParams(-1, -1)); bar.setVisibility(to == HELLO ? INVISIBLE : VISIBLE); strip.setVisibility(to == HELLO ? INVISIBLE : VISIBLE); title.setText(new String[] {"", "Your BlackBerry", "Software", "Gestures", "Keyboard", "Ready"}[to]); next.setVisibility(to == READY ? INVISIBLE : VISIBLE); refresh(); dots.invalidate();
        if (old != null) { while (pages.getChildCount() > 2) pages.removeViewAt(0); float w = getWidth(); if (still || w == 0) pages.removeView(old); else { DecelerateInterpolator d = new DecelerateInterpolator(2); now.setTranslationX(forward ? w : -w); now.animate().translationX(0).setDuration(320).setInterpolator(d); old.animate().translationX(forward ? -w : w).setDuration(320).setInterpolator(d).withEndAction(() -> pages.removeView(old)); } }
        now.sendAccessibilityEvent(AccessibilityEvent.TYPE_VIEW_FOCUSED);
    }
    private View make(int which) {
        LinearLayout l = new LinearLayout(a); l.setOrientation(LinearLayout.VERTICAL); l.setGravity(Gravity.CENTER_HORIZONTAL); l.setPadding(dp(26), dp(8), dp(26), dp(6)); art = new Art(which); l.addView(art, new LinearLayout.LayoutParams(-1, 0, 1));
        head = text(which == HELLO ? 42 : 27, Color.WHITE, true); body = text(16, SOFT, false); body.setLineSpacing(0, 1.18f); LinearLayout.LayoutParams h = new LinearLayout.LayoutParams(-1, -2), b = new LinearLayout.LayoutParams(-1, -2); h.topMargin = dp(8); b.topMargin = dp(8); l.addView(head, h); l.addView(body, b); action = null;
        switch (which) {
            case HELLO: head.setText(HELLOS[0]); body.setText("DroidBerry runs BlackBerry 10.\nLet\u2019s get your phone ready."); action = add(l, "Get started", v -> go(COLOUR)); break;
            case COLOUR: { head.setText("Pick your colour"); body.setText("You can change it later with the button at the bottom right."); LinearLayout r = new LinearLayout(a); r.setGravity(Gravity.CENTER); TextView[] t = new TextView[2]; for (int k = 0; k < 2; k++) { int c = k; t[k] = segment(k == PhoneView.WHITE ? "White" : "Black"); t[k].setOnClickListener(v -> { colour(c); for (int j = 0; j < 2; j++) t[j].setSelected(j == c); }); t[k].setSelected(k == prefs.getInt("body", PhoneView.WHITE)); r.addView(t[k], new LinearLayout.LayoutParams(dp(120), dp(46))); } art.pick = c -> { colour(c); for (int j = 0; j < 2; j++) t[j].setSelected(j == c); }; row(l, r); break; }
            case SOFTWARE: action = add(l, "", v -> { if (busy) host.cancelUnpack(); else if (ready) go(GESTURES); else host.choose(); }); break;
            case GESTURES: { LinearLayout r = new LinearLayout(a); r.setGravity(Gravity.CENTER); showMove(0); TextView p = button("Previous", false), n = button("Next one", false); p.setOnClickListener(v -> showMove(move + MOVES.length - 1)); n.setOnClickListener(v -> showMove(move + 1)); LinearLayout.LayoutParams q = new LinearLayout.LayoutParams(dp(120), dp(46)); q.setMargins(dp(5), 0, dp(5), 0); r.addView(p, q); r.addView(n, q); body.setMinLines(2); row(l, r); break; }
            case KEYS: { head.setText("Keys you can feel"); body.setText("Hold a letter for a capital. Press alt for the small characters, sym for more. Press either twice to lock it.\n\nHow strongly should the keys click?"); String[] n = {"Off", "Light", "Medium", "Strong"}; TextView[] t = new TextView[4]; LinearLayout r = new LinearLayout(a); r.setGravity(Gravity.CENTER); for (int k = 0; k < 4; k++) { int c = k; t[k] = segment(n[k]); t[k].setSelected(k == prefs.getInt("haptics", 2)); t[k].setOnClickListener(v -> { for (int j = 0; j < 4; j++) t[j].setSelected(j == c); prefs.edit().putInt("haptics", c).apply(); PhoneView.click(a, c); }); r.addView(t[k], new LinearLayout.LayoutParams(0, dp(46), 1)); } row(l, r); break; }
            case READY: action = add(l, "Start BlackBerry 10", v -> host.finish()); break;
        }
        return l;
    }
    private TextView add(LinearLayout l, String s, OnClickListener c) { TextView t = button(s, true); t.setOnClickListener(c); LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(dp(230), dp(50)); p.topMargin = dp(20); l.addView(t, p); return t; }
    private void row(LinearLayout l, View r) { LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, -2); p.topMargin = dp(18); l.addView(r, p); }
    /** One choice of several, like BB10's segmented control: the chosen one has a cyan line on top. */
    private TextView segment(String s) {
        TextView t = text(15, Color.WHITE, false); t.setText(s); t.setFocusable(true); StateListDrawable d = new StateListDrawable(); d.addState(new int[] {android.R.attr.state_selected}, new Segment(true)); d.addState(new int[] {}, new Segment(false)); t.setBackground(d); return t;
    }
    private final class Segment extends android.graphics.drawable.Drawable {
        final boolean on; final Paint p = new Paint(); Segment(boolean on) { this.on = on; }
        @Override public void draw(Canvas c) { RectF b = new RectF(getBounds()); p.setShader(new LinearGradient(0, b.top, 0, b.bottom, on ? 0xFF46525B : 0xFF2A2F34, on ? 0xFF303A42 : 0xFF1E2226, Shader.TileMode.CLAMP)); c.drawRect(b, p); p.setShader(null); p.setColor(0xFF0E1114); c.drawRect(b.right - dp(1), b.top, b.right, b.bottom, p); if (on) { p.setColor(CYAN); c.drawRect(b.left, b.top, b.right, b.top + dp(3), p); } }
        @Override public void setAlpha(int v) { } @Override public void setColorFilter(android.graphics.ColorFilter f) { } @Override public int getOpacity() { return android.graphics.PixelFormat.OPAQUE; }
    }
    private void colour(int c) { host.colour(c); if (art != null) art.invalidate(); }
    private void showMove(int m) { move = m % MOVES.length; moveAt = SystemClock.uptimeMillis(); head.setText(MOVES[move][0]); body.setText(MOVES[move][1]); if (art != null) art.invalidate(); }

    // ---- the software's progress, told by the activity
    void unpacking(int pc, String what) { busy = true; ready = false; problem = null; percent = pc; doing = what; refresh(); }
    void unpacked() { busy = false; ready = true; percent = 100; Logo.fonts(new java.io.File(a.getFilesDir(), "bb10")); phones = null; refresh(); }
    void failed(String why) { busy = false; ready = false; percent = 0; problem = why; if (page > SOFTWARE) go(SOFTWARE); refresh(); }
    private void refresh() {
        strip.invalidate(); if (art != null) art.invalidate(); next.setEnabled(page != SOFTWARE || ready || busy); if (action == null) return;
        if (page == SOFTWARE) {
            head.setText(ready ? "BlackBerry 10 is on this phone" : busy ? "Unpacking" : problem != null ? "That did not work" : "Add BlackBerry 10");
            body.setText(ready ? "The software is unpacked and ready." : busy ? (doing.isEmpty() ? "" : doing + "\u2026\n") + "This takes a few minutes, once. Press Next and look around in the meantime." : problem != null ? problem : "Choose the BlackBerry Passport autoloader (.exe) from your files. It is unpacked on this phone and needs about 3 GB of free space.");
            action.setText(ready ? "Continue" : busy ? "Cancel" : problem != null ? "Choose another file" : "Choose file");
        } else if (page == READY) { head.setText(ready ? "You\u2019re all set" : "Almost there"); body.setText(ready ? "Your BlackBerry is ready." : "BlackBerry 10 is still being unpacked. You can start as soon as that is done."); action.setEnabled(ready); }
    }

    // ---- pictures
    private Bitmap phone(int color, int width) { if (phones == null || phones[0].getWidth() != width) phones = new Bitmap[] {PhoneView.picture(a, prefs, width, 0, (c, r) -> home(c, r)), PhoneView.picture(a, prefs, width, 1, (c, r) -> home(c, r))}; return phones[color]; }
    private static final int[] TILES = {0xFFF2C230, 0xFF3B3F98, 0xFF7AA32C, 0xFF2B2F33, 0xFFF0B400, 0xFF4B4F54, 0xFF1C7FCB, 0xFF87418D, 0xFF5E9A2B, 0xFF3A3A8E, 0xFFC4272E, 0xFF5B5E62, 0xFF1E1F21, 0xFF1D93E0, 0xFF1A6FB8};
    /** A small home screen of coloured tiles. */
    private static void home(Canvas c, RectF r) { night(c, r); status(c, r); grid(c, r, 0); }
    private static void night(Canvas c, RectF r) { Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); p.setShader(new LinearGradient(r.left, r.top, r.right, r.bottom, new int[] {0xFF0A0F16, 0xFF14263A, 0xFF351A52}, null, Shader.TileMode.CLAMP)); c.drawRect(r, p); p.setShader(new RadialGradient(r.right, r.bottom, r.width() * 0.8f, 0x887A3FC0, 0, Shader.TileMode.CLAMP)); c.drawRect(r, p); }
    private static void status(Canvas c, RectF r) { Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); float w = r.width(); p.setColor(0xFFF0F2F4); p.setTypeface(Logo.keyFace()); p.setTextSize(w * 0.05f); p.setTextAlign(Paint.Align.CENTER); c.drawText("11:35", r.centerX(), r.top + w * 0.058f, p); c.drawRoundRect(r.left + w * 0.03f, r.top + w * 0.022f, r.left + w * 0.085f, r.top + w * 0.05f, w * 0.005f, w * 0.005f, p); for (int i = 0; i < 4; i++) c.drawRect(r.right - w * (0.08f - i * 0.014f), r.top + w * (0.045f - i * 0.008f), r.right - w * (0.071f - i * 0.014f), r.top + w * 0.052f, p); }
    private static void grid(Canvas c, RectF r, float dx) { Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); float w = r.width(), s = w * 0.1f; for (int i = 0; i < 15; i++) { float x = r.left + dx + w * (0.115f + (i % 5) * 0.193f), y = r.top + w * (0.2f + (i / 5) * 0.225f); p.setColor(TILES[i]); c.drawRoundRect(x - s / 2, y - s / 2, x + s / 2, y + s / 2, s * 0.14f, s * 0.14f, p); p.setColor(0x26FFFFFF); c.drawRoundRect(x - s / 2, y - s / 2, x + s / 2, y, s * 0.14f, s * 0.14f, p); p.setColor(0xB3FFFFFF); c.drawRoundRect(x - s * 0.42f, y + s * 0.72f, x + s * 0.42f, y + s * 0.79f, s * 0.04f, s * 0.04f, p); } }
    private static void hub(Canvas c, RectF r, float x) { Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); float w = r.width(); c.save(); c.translate(x, 0); p.setColor(0xFFFAFAFA); c.drawRect(r, p); p.setColor(0xFF0A8CC7); c.drawRect(r.left, r.top, r.right, r.top + w * 0.13f, p); p.setColor(Color.WHITE); p.setTypeface(Logo.keyFace()); p.setTextSize(w * 0.06f); c.drawText("BlackBerry Hub", r.left + w * 0.04f, r.top + w * 0.088f, p); int[] k = {0xFF1BB2E5, 0xFFF2B91E, 0xFF3B5998, 0xFF7AA32C, 0xFFF2B91E}; for (int i = 0; i < 5; i++) { float y = r.top + w * (0.17f + i * 0.165f); p.setColor(k[i]); c.drawRoundRect(r.left + w * 0.04f, y, r.left + w * 0.14f, y + w * 0.1f, w * 0.012f, w * 0.012f, p); p.setColor(0xFF3C4146); c.drawRect(r.left + w * 0.19f, y + w * 0.015f, r.left + w * (0.5f + (i * 37 % 20) / 100f), y + w * 0.042f, p); p.setColor(0xFFA5ABB0); c.drawRect(r.left + w * 0.19f, y + w * 0.065f, r.left + w * (0.68f + (i * 23 % 20) / 100f), y + w * 0.085f, p); p.setColor(0xFFDADDE0); c.drawRect(r.left, y + w * 0.13f, r.right, y + w * 0.133f, p); } c.restore(); }
    private static void app(Canvas c, RectF r) { Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); float w = r.width(); p.setColor(0xFFF7F7F7); c.drawRect(r, p); p.setColor(0xFF7AA32C); c.drawRect(r.left, r.top, r.right, r.top + w * 0.14f, p); p.setColor(0xFFC9CED2); for (int i = 0; i < 4; i++) c.drawRect(r.left + w * 0.07f, r.top + w * (0.24f + i * 0.16f), r.right - w * (0.1f + i * 31 % 23 / 100f), r.top + w * (0.29f + i * 0.16f), p); }
    private static float ease(float t) { t = Math.max(0, Math.min(1, t)); return t * t * (3 - 2 * t); }

    private final class Art extends View {
        final int which; final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); java.util.function.IntConsumer pick; private int hello; private float chosen = -1;
        Art(int which) { super(a); this.which = which; setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO); }
        @Override public boolean onTouchEvent(MotionEvent e) { if (pick == null) return false; if (e.getAction() == MotionEvent.ACTION_UP) pick.accept(e.getX() < getWidth() / 2f ? 0 : 1); return true; }
        @Override protected void onDraw(Canvas c) {
            float w = getWidth(), h = getHeight(), t = still ? 60 : (SystemClock.uptimeMillis() - pageAt) / 1000f; if (w == 0 || h < dp(40)) return; boolean run = !still;
            switch (which) {
                case HELLO: hello(c, w, h, t); break;
                case COLOUR: { int sel = prefs.getInt("body", PhoneView.WHITE); if (chosen < 0) chosen = sel; float d = sel - chosen; chosen = still || Math.abs(d) < 0.004f ? sel : chosen + d * 0.16f; float pw = Math.min(w * 0.47f, h * 0.88f / 1.802f); for (int o = 0; o < 2; o++) { int k = o == 0 ? 1 - sel : sel; float near = k == 0 ? 1 - chosen : chosen, z = 0.8f + 0.2f * near, x = w / 2 + (k == 0 ? -1 : 1) * w * 0.235f; Bitmap b = phone(k, Math.round(pw)); float bw = pw * z, bh = bw * b.getHeight() / b.getWidth(), y = h * 0.5f; glow(c, x, y, bw * 1.05f, CYAN, 0.42f * near); p.setAlpha(Math.round(255 * (0.72f + 0.28f * near))); p.setFilterBitmap(true); c.drawBitmap(b, null, new RectF(x - bw / 2, y - bh / 2, x + bw / 2, y + bh / 2), p); p.setAlpha(255); } run = chosen != sel; break; }
                case SOFTWARE: case READY: ring(c, w, h, t); run &= busy || t < 1; break;
                case GESTURES: { float m = still ? 0.62f : (SystemClock.uptimeMillis() - moveAt) / 3400f; if (m > 1 && !still) { moveAt = SystemClock.uptimeMillis(); m = 0; } gesture(c, w, h, m); break; }
                case KEYS: keys(c, w, h, t); break;
            }
            if (run) postInvalidateOnAnimation();
        }
        private void glow(Canvas c, float x, float y, float r, int color, float k) { if (k <= 0) return; Paint q = new Paint(); q.setShader(new RadialGradient(x, y, r, new int[] {(Math.round(255 * k) << 24) | color & 0xFFFFFF, color & 0xFFFFFF}, null, Shader.TileMode.CLAMP)); c.drawCircle(x, y, r, q); }
        private void hello(Canvas c, float w, float h, float t) {
            float s = Math.min(w * 0.42f, h * 0.36f) / Logo.WIDTH, mw = s * Logo.WIDTH, cy = h * 0.46f, x = w / 2 - mw / 2, y = cy - s * Logo.HEIGHT / 2; glow(c, w / 2, cy, mw * (1.15f + 0.08f * (float)Math.sin(t * 1.3)), 0xFF1BA3DE, 0.34f * ease(t / 1.6f)); p.setColor(Color.WHITE);
            for (int i = 0; i < Logo.COUNT; i++) { float k = ease((t - 0.15f - i * 0.09f) / 0.5f); if (k <= 0) continue; float pulse = 0.88f + 0.12f * (float)Math.sin(t * 2 - i * 0.55); p.setAlpha(Math.round(255 * k * pulse)); c.save(); c.translate(0, (1 - k) * -s * 1.1f); Logo.seed(c, i, x, y, s, p); c.restore(); } p.setAlpha(255);
            if (art != this) return; int n = (int)(t / 2.4f) % HELLOS.length; float f = still ? 0.5f : t / 2.4f % 1; if (n != hello) { hello = n; head.setText(HELLOS[n]); head.setContentDescription("Hello"); } head.setAlpha(Math.min(1, Math.min(f, 1 - f) * 7));
        }
        private void ring(Canvas c, float w, float h, float t) {
            float r = Math.min(w, h) * 0.29f, cx = w / 2, cy = h / 2; glow(c, cx, cy, r * 1.9f, CYAN, 0.25f); p.setStyle(Paint.Style.STROKE); p.setStrokeCap(Paint.Cap.ROUND); p.setStrokeWidth(r * 0.07f); p.setColor(0x33FFFFFF); c.drawCircle(cx, cy, r, p); RectF o = new RectF(cx - r, cy - r, cx + r, cy + r);
            if (busy) { p.setColor(CYAN); c.drawArc(o, -90, 3.6f * percent, false, p); if (!still) { p.setColor(0x99FFFFFF); c.drawArc(o, t * 150 % 360, 16, false, p); } p.setStyle(Paint.Style.FILL); p.setColor(Color.WHITE); p.setTextAlign(Paint.Align.CENTER); p.setTypeface(Logo.light()); p.setTextSize(r * 0.62f); c.drawText(percent + "%", cx, cy + r * 0.22f, p); }
            else if (ready) { p.setColor(CYAN); float k = ease(t / 0.6f), m = ease((t - 0.35f) / 0.4f); c.drawArc(o, -90, 360 * k, false, p); p.setStrokeWidth(r * 0.1f); p.setColor(Color.WHITE); p.setStrokeJoin(Paint.Join.ROUND); if (m > 0) { Path q = new Path(); q.moveTo(cx - r * 0.42f, cy + r * 0.02f); float u = Math.min(1, m * 2.5f), v = Math.max(0, (m - 0.4f) / 0.6f); q.lineTo(cx - r * 0.42f + r * 0.3f * u, cy + r * 0.02f + r * 0.3f * u); if (v > 0) q.lineTo(cx - r * 0.12f + r * 0.58f * v, cy + r * 0.32f - r * 0.62f * v); c.drawPath(q, p); } }
            else { p.setStyle(Paint.Style.FILL); p.setColor(problem != null ? 0xFFE5A03A : Color.WHITE); if (problem != null) { p.setTextAlign(Paint.Align.CENTER); p.setTypeface(Logo.light()); p.setTextSize(r * 1.1f); c.drawText("!", cx, cy + r * 0.4f, p); } else Logo.mark(c, cx, cy, r * 1.1f, p); }
            p.setStyle(Paint.Style.FILL);
        }
        private void gesture(Canvas c, float w, float h, float m) {
            float pw = Math.min(w * 0.72f, h * 0.96f / 1.802f); Bitmap b = phone(prefs.getInt("body", PhoneView.WHITE), Math.round(pw)); float ph = b.getHeight(), x = (w - pw) / 2, y = (h - ph) / 2; p.setFilterBitmap(true); c.drawBitmap(b, x, y, p); float bw = pw * 0.982f, bx = x + (pw - bw) / 2; RectF g = new RectF(bx + bw * 0.066f, y + bw * 0.285f, bx + bw * 0.934f, y + bw * 1.153f); float s = g.width(), k = ease((m - 0.18f) / 0.45f), fx = g.centerX(), fy = g.bottom + s * 0.03f, seen = Math.min(ease(m / 0.12f), 1 - ease((m - 0.72f) / 0.12f)); c.save(); c.clipRect(g); night(c, g);
            switch (move) {
                case 0: { float z = 1 - 0.68f * k; status(c, g); float tx = g.left + s * 0.035f, ty = g.top + s * 0.1f; c.save(); c.translate((tx - g.left) * k, (ty - g.top) * k); c.scale(z, z, g.left, g.top); app(c, g); c.restore(); fy -= s * 0.62f * k; break; }
                case 1: { float up = ease((m - 0.15f) / 0.2f), side = ease((m - 0.36f) / 0.3f); hub(c, g, -s * 0.12f * (1 - side)); c.save(); float z = 1 - 0.12f * up; c.translate(s * 0.72f * side, 0); c.scale(z, z, g.centerX(), g.centerY()); app(c, g); c.restore(); fy -= s * 0.35f * up; fx = g.left + s * 0.3f + s * 0.5f * side; break; }
                case 2: { status(c, g); grid(c, g, 0); float d = s * 0.5f * k; Paint q = new Paint(Paint.ANTI_ALIAS_FLAG); q.setColor(0xF0202428); c.drawRect(g.left, g.top, g.right, g.top + d, q); c.save(); c.clipRect(g.left, g.top, g.right, g.top + d); for (int i = 0; i < 6; i++) { float qx = g.left + s * (0.18f + i % 3 * 0.32f), qy = g.top + d - s * (0.36f - i / 3 * 0.22f); q.setColor(i % 4 == 1 ? 0xFF4A5157 : CYAN); c.drawCircle(qx, qy, s * 0.06f, q); } c.restore(); fy = g.top - s * 0.03f + s * 0.5f * k; break; }
                default: { float two = m < 0.5f ? ease((m - 0.12f) / 0.25f) : 1 + ease((m - 0.52f) / 0.25f), off = two * s; status(c, g); hub(c, g, -off); c.save(); c.translate(s - off, 0); for (int i = 0; i < 4; i++) { float qx = g.left + s * (0.06f + i % 2 * 0.46f), qy = g.top + s * (0.12f + i / 2 * 0.42f); c.save(); c.translate(qx - g.left, qy - g.top); c.scale(0.41f, 0.38f, g.left, g.top); if (i % 3 == 0) app(c, g); else hub(c, g, 0); c.restore(); } c.restore(); grid(c, g, 2 * s - off); float f = m < 0.5f ? ease((m - 0.12f) / 0.25f) : ease((m - 0.52f) / 0.25f); fx = g.left + s * (0.8f - 0.55f * f); fy = g.centerY(); seen = Math.min(seen, m < 0.5f ? 1 - ease((m - 0.38f) / 0.06f) : ease((m - 0.46f) / 0.05f)); }
            }
            c.restore(); glow(c, fx, fy, s * 0.15f, CYAN, 0.95f * seen); p.setColor(Color.WHITE); p.setAlpha(Math.round(225 * Math.max(0, seen))); c.drawCircle(fx, fy, s * 0.045f, p); p.setAlpha(255);
        }
        /** The keyboard up close, typing a word. */
        private void keys(Canvas c, float w, float h, float t) {
            float pw = w * 1.02f, x = (w - pw) / 2; Bitmap b = big(Math.round(pw)); float bw = pw * 0.982f, from = bw * 1.17f, ph = bw * 0.634f; if (ph > h * 0.9f) { float z = h * 0.9f / ph; c.scale(z, z, w / 2, h / 2); } float y = h / 2 - ph / 2; glow(c, w / 2, h / 2, w * 0.6f, 0xFF2F6BD8, 0.35f); c.save(); Path q = new Path(); q.addRoundRect(new RectF(x, y, x + pw, y + ph), dp(6), dp(6), Path.Direction.CW); c.clipPath(q); c.drawBitmap(b, x, y - from, p); c.restore();
            int n = (int)(t / 0.45f) % 9; float f = t / 0.45f % 1; float[][] at = {{5, 1}, {2, 0}, {8, 1}, {8, 1}, {8, 0}}; if (!still && n < 5) glow(c, x + (pw - bw) / 2 + bw * (0.023f + 0.0954f * (at[n][0] + 0.5f)), y - from + bw * (1.2f + 0.1205f * at[n][1] + 0.07f), bw * 0.085f, CYAN, 0.85f * (1 - f));
        }
        private Bitmap close; private Bitmap big(int width) { int k = prefs.getInt("body", PhoneView.WHITE); if (close == null) close = PhoneView.picture(a, prefs, width, k, (c, r) -> night(c, r)); return close; }
    }

    /** Broad ribbons of light over deep blue, slowly turning. */
    private final class Waves extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG), line = new Paint(Paint.ANTI_ALIAS_FLAG); private final Path q = new Path(); private Shader base; private final Shader[] band = new Shader[4]; private int bw, bh; private final int[] ink = {0x661A9BE0, 0x555A3BC4, 0x5512C4D8, 0x448E3AC0};
        Waves() { super(a); setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO); line.setStyle(Paint.Style.STROKE); }
        @Override protected void onDraw(Canvas c) {
            int w = getWidth(), h = getHeight(); if (w == 0) return; if (base == null || bw != w || bh != h) { bw = w; bh = h; base = new LinearGradient(0, 0, w * 0.35f, h, new int[] {0xFF02060B, 0xFF05182A, 0xFF0A1C3C, 0xFF12092A}, new float[] {0, 0.4f, 0.75f, 1}, Shader.TileMode.CLAMP); for (int i = 0; i < 4; i++) band[i] = new LinearGradient(0, 0, w, h * 0.12f, new int[] {ink[i] & 0xFFFFFF, ink[i], ink[i] & 0xFFFFFF | 0x12000000}, new float[] {0, 0.62f, 1}, Shader.TileMode.CLAMP); }
            p.setShader(base); c.drawRect(0, 0, w, h, p); double t = still ? 3 : SystemClock.uptimeMillis() % 3600000 / 1000.0;
            for (int i = 0; i < 4; i++) {
                float a1 = (float)Math.sin(t * 0.21 + i * 1.7), a2 = (float)Math.sin(t * 0.16 + i * 2.3 + 1), a3 = (float)Math.sin(t * 0.13 + i), y = h * (0.62f + i * 0.055f), k = h * 0.11f, d = h * (0.05f + 0.02f * a3 + i * 0.012f);
                float y0 = y + a1 * k, y1 = y - k * 1.5f + a2 * k, y2 = y + k * 1.3f + a3 * k, y3 = y - k * 0.8f + a1 * k; q.rewind(); q.moveTo(-10, y0); q.cubicTo(w * 0.33f, y1, w * 0.62f, y2, w + 10, y3); q.lineTo(w + 10, y3 + d * 0.4f); q.cubicTo(w * 0.66f, y2 + d * 2.2f, w * 0.3f, y1 + d * 1.6f, -10, y0 + d * 0.5f); q.close(); p.setShader(band[i]); c.drawPath(q, p);
                q.rewind(); q.moveTo(-10, y0); q.cubicTo(w * 0.33f, y1, w * 0.62f, y2, w + 10, y3); line.setShader(band[i]); line.setStrokeWidth(dp(1.4f)); c.drawPath(q, line);
            }
            if (!still) postInvalidateOnAnimation();
        }
    }
    /** The thin line under the title bar: how far the unpacking is. */
    private final class Strip extends View {
        private final Paint p = new Paint(); Strip() { super(a); setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO); }
        @Override protected void onDraw(Canvas c) { p.setColor(busy ? 0xFF10303F : CYAN); c.drawRect(0, 0, getWidth(), getHeight(), p); if (busy) { p.setColor(CYAN); c.drawRect(0, 0, getWidth() * percent / 100f, getHeight(), p); } }
    }
    private final class Dots extends View {
        private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG); Dots() { super(a); setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO); }
        @Override protected void onDraw(Canvas c) { for (int i = 0; i <= READY; i++) { p.setColor(i == page ? CYAN : 0x55FFFFFF); c.drawCircle(getWidth() / 2f + (i - READY / 2f) * dp(16), getHeight() / 2f, dp(i == page ? 4 : 3), p); } }
    }
}
