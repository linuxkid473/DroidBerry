package bb10.passport;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Typeface;
import java.io.File;

/** The seven seeds and the lettering, drawn from scratch, and the typefaces the app uses. */
final class Logo {
    private static final float[][] SEEDS = {{0, 0}, {1, 0}, {0, 1}, {1, 1}, {2, 0.56f}, {1, 2}, {2, 1.56f}};
    static final float WIDTH = 3.2f, HEIGHT = 2.36f;      // in seed widths
    static final int COUNT = 7;
    private static Typeface keys, name, light, text;

    /** Slate, BlackBerry's own lettering, is part of the user's image, so it is there as soon as that is unpacked. */
    static boolean fonts(File root) {
        if (keys != null) return false; String d = "os/usr/fonts/font_repository/monotype/SlatePro-"; keys = load(root, d + "Bold.ttf"); name = load(root, d + "MediumItalic.ttf"); light = load(root, d + "Light.ttf"); text = load(root, "os/usr/fonts/font_repository/monotype/SlatePro.ttf"); return keys != null;
    }
    private static Typeface load(File root, String n) { File f = new File(root, n); if (!f.exists()) return null; try { Typeface t = Typeface.createFromFile(f); return t == null || t.equals(Typeface.DEFAULT) ? null : t; } catch (RuntimeException e) { return null; } }
    static Typeface keyFace() { return keys != null ? keys : Typeface.create("sans-serif", Typeface.BOLD); }
    static Typeface text() { return text != null ? text : Typeface.create("sans-serif", Typeface.NORMAL); }
    static Typeface light() { return light != null ? light : Typeface.create("sans-serif-light", Typeface.NORMAL); }

    /** One seed: straight on the left, round on the right, leaning a little. */
    static void seed(Canvas c, int i, float x, float y, float s, Paint p) {
        float[] a = SEEDS[i]; float w = s, h = s * 0.64f, lean = s * 0.09f, px = x + a[0] * s * 1.09f - a[1] * s * 0.12f + s * 0.24f, py = y + a[1] * s * 0.86f; Path q = new Path();
        q.moveTo(px + lean + w * 0.06f, py); q.lineTo(px + w * 0.62f, py); q.cubicTo(px + w * 1.08f, py, px + w * 1.04f, py + h, px + w * 0.5f, py + h); q.lineTo(px + w * 0.04f, py + h); q.quadTo(px - w * 0.03f, py + h, px, py + h * 0.9f); q.lineTo(px + lean, py + h * 0.1f); q.quadTo(px + lean * 1.2f, py, px + lean + w * 0.06f, py); q.close(); c.drawPath(q, p);
    }
    static void mark(Canvas c, float cx, float cy, float width, Paint p) { float s = width / WIDTH; for (int i = 0; i < COUNT; i++) seed(c, i, cx - width / 2, cy - s * HEIGHT / 2, s, p); }

    /** Mark and name side by side, centred; size is the height of the capital B. */
    static void word(Canvas c, float cx, float cy, float size, Paint p) {
        Paint t = new Paint(p); t.setTypeface(name != null ? name : Typeface.create("sans-serif-medium", Typeface.BOLD_ITALIC)); t.setTextSize(size * 1.47f); t.setTextAlign(Paint.Align.LEFT);
        float tw = t.measureText("BlackBerry"), m = size * 1.42f, gap = size * 0.22f, x = cx - (tw + m + gap) / 2; mark(c, x + m / 2, cy - size * 0.08f, m, p); c.drawText("BlackBerry", x + m + gap, cy + size * 0.5f, t);
    }
    private Logo() {}
}
