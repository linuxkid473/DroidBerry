package bb10.passport;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.view.View;

/** The gear in the bottom right corner that opens the menu, whatever phone is on the screen. */
final class MenuButton extends View {
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
    MenuButton(Context c, Runnable open) {
        super(c); setContentDescription("DroidBerry menu"); setFocusable(true); setOnClickListener(v -> open.run());
    }
    @Override protected void onDraw(Canvas c) {
        float cx = getWidth() / 2f, cy = getHeight() / 2f, r = Math.min(cx, cy) * 0.62f;
        p.setStyle(Paint.Style.FILL); p.setColor(isPressed() ? 0xFF0A8CC7 : 0xB0202428); c.drawCircle(cx, cy, r * 1.45f, p);
        p.setColor(0xFFD5D9DD);
        for (int i = 0; i < 8; i++) { c.save(); c.rotate(i * 45, cx, cy); c.drawRoundRect(cx - r * 0.17f, cy - r, cx + r * 0.17f, cy - r * 0.5f, r * 0.06f, r * 0.06f, p); c.restore(); }
        p.setStyle(Paint.Style.STROKE); p.setStrokeWidth(r * 0.34f); c.drawCircle(cx, cy, r * 0.48f, p);
    }
    @Override protected void drawableStateChanged() { super.drawableStateChanged(); invalidate(); }
}
