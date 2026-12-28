package org.csrecomp.crimsonskies;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.view.MotionEvent;
import android.view.View;

/**
 * The on-screen controls, a faint layer over SDL's surface. It takes every touch while it shows, and it is gone (all
 * let go) while a controller is connected. It never takes the focus: controller keys must keep reaching SDL.
 */
final class TouchControlsView extends View {
    private static final long CHECK_MS = 500;

    private final TouchModel model = new TouchModel();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private TouchModel.State sent = new TouchModel.State();
    private boolean backDown;  // the on-screen BACK opens the cheats, as a controller's Select does

    private final Runnable watchController = new Runnable() {
        @Override
        public void run() {
            boolean hide = CsActivity.nativeHasGamepad();
            if (hide != (getVisibility() == GONE)) {
                release();
                setVisibility(hide ? GONE : VISIBLE);
            }
            postDelayed(this, CHECK_MS);
        }
    };

    private final Runnable afterTap = this::push;

    TouchControlsView(Context context) {
        super(context);
        setFocusable(false);
        setFocusableInTouchMode(false);
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setTypeface(Typeface.DEFAULT_BOLD);
    }

    /** Let go of everything. */
    void release() {
        model.cancelAll();
        push();
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        post(watchController);
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(watchController);
        release();
        super.onDetachedFromWindow();
    }

    @Override
    protected void onSizeChanged(int w, int h, int oldw, int oldh) {
        model.layout(w, h);
        release();
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        // a gesture begun before a controller took over still arrives here: ignore it
        if (getVisibility() != VISIBLE) return true;
        long now = SystemClock.uptimeMillis();
        int i = e.getActionIndex();
        int action = e.getActionMasked();
        // a canceled pointer (a palm) is neither moved nor a tap
        boolean canceled = (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP)
                && (e.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
        if (action == MotionEvent.ACTION_DOWN) model.forgetPointers();
        // every event carries where all the fingers are, a batched move where they were on the way, and a finger's last
        // step may come only with its own or another one's lift
        if (action != MotionEvent.ACTION_CANCEL) {
            for (int h = 0; h < e.getHistorySize(); h++)
                for (int p = 0; p < e.getPointerCount(); p++)
                    if (!canceled || p != i)
                        model.move(e.getPointerId(p), e.getHistoricalX(p, h), e.getHistoricalY(p, h), now);
            for (int p = 0; p < e.getPointerCount(); p++)
                if (!canceled || p != i) model.move(e.getPointerId(p), e.getX(p), e.getY(p), now);
        }
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN:
                model.down(e.getPointerId(i), e.getX(i), e.getY(i), now, e.getEventTime());
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if (canceled) model.cancel(e.getPointerId(i));
                else model.up(e.getPointerId(i), now, e.getEventTime());
                break;
            case MotionEvent.ACTION_CANCEL:
                model.cancelAll();
                break;
            default:
                break;
        }
        push();
        return true;
    }

    private void push() {
        long now = SystemClock.uptimeMillis();
        TouchModel.State s = model.state(now);
        removeCallbacks(afterTap);
        long expiry = model.nextExpiry(); // nothing else reports the end of a held-over tap
        if (expiry != 0) postDelayed(afterTap, expiry - now);
        if (!s.equals(sent)) {
            sent = s;
            CsActivity.nativeTouchPad(s.buttons & ~TouchModel.BACK, s.analog, s.lx, s.ly, s.rx, s.ry);
        }
        boolean back = (s.buttons & TouchModel.BACK) != 0;
        boolean pressed = back && !backDown;
        backDown = back;
        if (pressed) post(() -> ((CsActivity) getContext()).showCheats());  // after this touch event is done with
        invalidate();
    }

    @Override
    protected void onDraw(Canvas canvas) {
        float scale = model.scale();
        line.setStrokeWidth(5 * scale);
        for (TouchModel.Control c : model.buttons) {
            boolean down = model.pressed(c);
            paint(down, false);
            if (c.box) {
                RectF r = new RectF(c.x - c.halfWidth, c.y - c.r, c.x + c.halfWidth, c.y + c.r);
                canvas.drawRoundRect(r, c.r, c.r, fill);
                canvas.drawRoundRect(r, c.r, c.r, line);
                label(canvas, c.label, c.x, c.y, 28 * scale);
            } else {
                canvas.drawCircle(c.x, c.y, c.r, fill);
                canvas.drawCircle(c.x, c.y, c.r, line);
                float size = Math.min(42 * scale, c.r * 0.48f);
                label(canvas, c.label, c.x, c.sub == null ? c.y : c.y - 14 * scale, size);
                if (c.sub != null) label(canvas, c.sub, c.x, c.y + 28 * scale, 24 * scale);
            }
        }
        stick(canvas, model.leftStick);
        stick(canvas, model.rightStick);
    }

    private void stick(Canvas canvas, TouchModel.Control c) {
        float scale = model.scale();
        TouchModel.Pointer p = model.holding(c);
        float x = p == null ? c.x : p.originX, y = p == null ? c.y : p.originY;
        paint(p != null, true);
        canvas.drawCircle(x, y, c.r, fill);
        canvas.drawCircle(x, y, c.r, line);
        float kx = p == null ? x : x + p.dx * c.r, ky = p == null ? y : y + p.dy * c.r;
        paint(p != null || (c == model.rightStick && model.clicked()), false);
        canvas.drawCircle(kx, ky, c.r * 0.42f, fill);
        canvas.drawCircle(kx, ky, c.r * 0.42f, line);
        label(canvas, c.label, kx, c.sub == null ? ky : ky - 14 * scale, 32 * scale);
        if (c.sub != null) label(canvas, c.sub, kx, ky + 22 * scale, 24 * scale);
    }

    private void paint(boolean down, boolean ring) {
        fill.setColor(down && !ring ? 0x70FFFFFF : 0x38000000);
        line.setColor(down ? 0xD0FFFFFF : 0x70FFFFFF);
    }

    private void label(Canvas canvas, String s, float x, float y, float size) {
        text.setTextSize(size);
        text.setColor(0xB0FFFFFF);
        canvas.drawText(s, x, y - (text.ascent() + text.descent()) / 2, text);
    }
}
