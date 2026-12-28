package org.csrecomp.crimsonskies;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;

/**
 * The on-screen controls without anything of Android: where they are, what the fingers on them mean, and the controller
 * state that results (tools on the PC test it, TouchModelTest). Positions are designed on a 2340x1080 screen.
 */
final class TouchModel {
    static final int START = 0x10, BACK = 0x20, R3 = 0x80;
    // bit numbers of the analog buttons, as input::Pad::analog
    static final int A = 0, B = 1, X = 2, Y = 3, BLACK = 4, WHITE = 5, LT = 6, RT = 7;
    static final int NONE = -1;
    /** A tap is held at least this long, so that the game, which reads the pad once a frame, sees it. */
    static final long MIN_PRESS_MS = 80;
    private static final float DEAD_ZONE = 0.08f;
    // the right stick's click (R3): a tap is a touch this short that stays put; a touch this soon after it keeps the
    // stick clicked for as long as it lasts, for the moves that need the click with the stick deflected
    static final long TAP_MS = 250, SECOND_TOUCH_MS = 350;
    private static final float TAP_TRAVEL = 0.25f;
    private static final long NEVER = Long.MIN_VALUE / 2;

    static final class Control {
        final String label, sub;
        final int buttons, analog;
        final boolean stick, slides, box;
        float x, y, r;   // screen pixels (layout)
        float halfWidth; // box only; its half height is r

        Control(String label, String sub, int buttons, int analog, boolean stick, boolean slides, boolean box) {
            this.label = label;
            this.sub = sub;
            this.buttons = buttons;
            this.analog = analog;
            this.stick = stick;
            this.slides = slides;
            this.box = box;
        }

        /** 0 at the centre, 1 at the edge. */
        float distance(float px, float py) {
            if (box) return Math.max(Math.abs(px - x) / halfWidth, Math.abs(py - y) / r);
            return (float) Math.hypot(px - x, py - y) / r;
        }
    }

    /** A finger down: on a button, or holding a stick away from where it landed. */
    static final class Pointer {
        Control control;
        float originX, originY, dx, dy; // stick: where it landed, and the deflection in -1..1, y down
        boolean moved, click; // right stick: left the tap's travel; holds R3 (the second touch after a tap)
        long since;    // when it was handled: the held-over press counts from here
        long touched;  // when the finger landed: taps are judged by the finger's own times
    }

    static final class State {
        int buttons, analog, lx, ly, rx, ry;

        @Override
        public boolean equals(Object o) {
            if (!(o instanceof State)) return false;
            State s = (State) o;
            return buttons == s.buttons && analog == s.analog && lx == s.lx && ly == s.ly && rx == s.rx && ry == s.ry;
        }

        @Override
        public int hashCode() {
            return buttons * 31 + analog * 17 + lx + ly + rx + ry;
        }
    }

    final Control leftStick = new Control("STEER", null, 0, NONE, true, false, false);
    final Control rightStick = new Control("ROLL", "tap: trick", 0, NONE, true, false, false);
    final List<Control> buttons = new ArrayList<>();
    private final HashMap<Integer, Pointer> pointers = new HashMap<>();
    private final HashMap<Control, Long> lingering = new HashMap<>(); // tapped, held until the time
    private float width, height, scale;

    private final Control fire = button("FIRE", null, 0, RT, true);
    private final Control rocket = button("ROCKET", null, 0, LT, true);
    private final Control boost = button("BOOST", "Y", 0, Y, true);
    private final Control brake = button("BRAKE", "B", 0, B, true);
    private final Control a = button("A", null, 0, A, true);
    private final Control x = button("X", null, 0, X, false);
    private final Control black = button("BLACK", null, 0, BLACK, false);
    private final Control white = button("WHITE", null, 0, WHITE, false);
    // no button of its own: the right stick is clicked by tapping it
    private final Control rightClick = new Control("", null, R3, NONE, false, false, false);
    private long tapped = NEVER; // when the right stick was last tapped
    private final Control back = box("BACK", BACK);
    private final Control pause = box("PAUSE", START);

    private Control button(String label, String sub, int bits, int analog, boolean slides) {
        Control c = new Control(label, sub, bits, analog, false, slides, false);
        buttons.add(c);
        return c;
    }

    private Control box(String label, int bits) {
        Control c = new Control(label, null, bits, NONE, false, false, true);
        buttons.add(c);
        return c;
    }

    float scale() {
        return scale;
    }

    void layout(float w, float h) {
        width = w;
        height = h;
        scale = Math.min(h / 1080f, w / 2160f);
        left(leftStick, 330, 800, 170);
        left(x, 110, 470, 58);
        left(black, 260, 470, 58);
        left(white, 410, 470, 58);
        right(rightStick, 1590, 800, 140);
        right(fire, 2110, 800, 125);
        right(brake, 1885, 900, 85);
        right(boost, 2040, 555, 85);
        right(rocket, 1870, 690, 80);
        right(a, 2230, 570, 62);
        middle(back, 820, 1025);
        middle(pause, 1520, 1025);
    }

    private void left(Control c, float dx, float dy, float r) {
        place(c, dx * scale, dy, r);
    }

    private void right(Control c, float dx, float dy, float r) {
        place(c, width - (2340 - dx) * scale, dy, r);
    }

    private void middle(Control c, float dx, float dy) {
        place(c, width / 2 + (dx - 1170) * scale, dy, 30);
        c.halfWidth = 90 * scale;
    }

    private void place(Control c, float px, float dy, float r) {
        c.x = px;
        c.y = height - (1080 - dy) * scale;
        c.r = r * scale;
    }

    /** The finger holding this control, or null. */
    Pointer holding(Control c) {
        for (Pointer p : pointers.values()) if (p.control == c) return p;
        return null;
    }

    boolean pressed(Control c) {
        return holding(c) != null || lingering.containsKey(c);
    }

    private Control buttonAt(float px, float py, boolean slidingOnly) {
        Control best = null;
        float bestDistance = 1.15f; // a little past the drawn edge
        for (Control c : buttons) {
            if (slidingOnly && !c.slides) continue;
            float d = c.distance(px, py);
            if (d < bestDistance) {
                best = c;
                bestDistance = d;
            }
        }
        return best;
    }

    void down(int id, float px, float py, long now) {
        down(id, px, py, now, now);
    }

    void down(int id, float px, float py, long now, long at) {
        Control c = buttonAt(px, py, false);
        if (c == null) {
            // the right stick takes a touch on or near its ring; the left one anywhere in the lower left
            if (rightStick.distance(px, py) < 1.6f) c = rightStick;
            else if (px < leftStick.x + leftStick.r * 2.2f && py > height - 620 * scale) c = leftStick;
            if (c != null && holding(c) != null) c = null;
        }
        if (c == null) return;
        Pointer p = new Pointer();
        p.control = c;
        p.originX = px;
        p.originY = py;
        p.since = now;
        p.touched = at;
        p.click = c == rightStick && at - tapped <= SECOND_TOUCH_MS;
        pointers.put(id, p);
    }

    /** The right stick is clicked: just tapped, or held from the second touch on. */
    boolean clicked() {
        Pointer r = holding(rightStick);
        return lingering.containsKey(rightClick) || (r != null && r.click);
    }

    void move(int id, float px, float py, long now) {
        Pointer p = pointers.get(id);
        if (p == null) return;
        if (p.control.stick) {
            float dx = (px - p.originX) / p.control.r, dy = (py - p.originY) / p.control.r;
            float length = (float) Math.hypot(dx, dy);
            if (length > TAP_TRAVEL) p.moved = true;
            if (length <= DEAD_ZONE) {
                p.dx = p.dy = 0;
                return;
            }
            float out = (Math.min(length, 1) - DEAD_ZONE) / (1 - DEAD_ZONE);
            p.dx = dx / length * out;
            p.dy = dy / length * out;
        } else if (p.control.slides) {
            // the thumb rolls from one of its buttons to the next; between them the old one stays held
            Control c = buttonAt(px, py, true);
            if (c != null && c != p.control && c.distance(px, py) < 1) {
                linger(p, now); // a quick roll off a button still counts as a press
                p.control = c;
                p.since = now;
            }
        }
    }

    void up(int id, long now) {
        up(id, now, now);
    }

    void up(int id, long now, long at) {
        Pointer p = pointers.remove(id);
        if (p == null) return;
        if (!p.control.stick) linger(p, now);
        else if (p.control == rightStick) {
            boolean tap = !p.click && !p.moved && at - p.touched <= TAP_MS;
            if (tap) lingering.put(rightClick, now + MIN_PRESS_MS);
            tapped = tap ? at : NEVER;
        }
    }

    private void linger(Pointer p, long now) {
        if (now - p.since < MIN_PRESS_MS) lingering.merge(p.control, p.since + MIN_PRESS_MS, Math::max);
    }

    /** When the next held-over tap ends, or 0 with none. */
    long nextExpiry() {
        long next = 0;
        for (long until : lingering.values()) if (next == 0 || until < next) next = until;
        return next;
    }

    /** A new gesture starts: any finger still noted was never reported lifted. Taps being held stay. */
    void forgetPointers() {
        pointers.clear();
    }

    /** One finger taken away without counting as a tap. */
    void cancel(int id) {
        pointers.remove(id);
    }

    /** Everything let go at once (the app lost the screen, or a controller took over). */
    void cancelAll() {
        pointers.clear();
        lingering.clear();
        tapped = NEVER;
    }

    State state(long now) {
        lingering.values().removeIf(until -> until <= now);
        State s = new State();
        if (clicked()) s.buttons |= R3;
        for (Control c : buttons) {
            if (!pressed(c)) continue;
            s.buttons |= c.buttons;
            if (c.analog != NONE) s.analog |= 1 << c.analog;
        }
        Pointer l = holding(leftStick), r = holding(rightStick);
        // the controller's sticks have y up
        if (l != null) {
            s.lx = axis(l.dx);
            s.ly = axis(-l.dy);
        }
        if (r != null) {
            s.rx = axis(r.dx);
            s.ry = axis(-r.dy);
        }
        return s;
    }

    private static int axis(float v) {
        return Math.round(Math.max(-1, Math.min(1, v)) * 32767);
    }
}
