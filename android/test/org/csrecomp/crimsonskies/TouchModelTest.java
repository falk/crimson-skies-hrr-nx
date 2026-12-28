package org.csrecomp.crimsonskies;

/** PC test of the on-screen controls' logic on the S23 FE's screen: run by run.sh. */
public class TouchModelTest {
    static int failures = 0, checks = 0;

    static void check(boolean ok, String what) {
        checks++;
        if (!ok) {
            failures++;
            System.out.println("FAIL: " + what);
        }
    }

    static TouchModel.Control find(TouchModel m, String label) {
        for (TouchModel.Control c : m.buttons) if (c.label.equals(label)) return c;
        throw new AssertionError(label);
    }

    public static void main(String[] args) {
        int[][] screens = {{2340, 1080}, {1920, 1080}, {2400, 1080}, {1600, 720}};
        for (int[] s : screens) {
            String at = s[0] + "x" + s[1] + " ";
            TouchModel m = new TouchModel();
            m.layout(s[0], s[1]);
            // every button by itself: its bit and no other, and nothing after release
            for (TouchModel.Control c : m.buttons) {
                m.down(1, c.x, c.y, 0);
                TouchModel.State st = m.state(10);
                check(st.buttons == c.buttons && st.analog == (c.analog < 0 ? 0 : 1 << c.analog), at + c.label);
                check(st.lx == 0 && st.ly == 0 && st.rx == 0 && st.ry == 0, at + c.label + " sticks");
                m.up(1, 500);
                check(m.state(501).equals(new TouchModel.State()), at + c.label + " release");
                check(c.x - c.r >= 0 && c.x + c.r <= s[0] && c.y - c.r >= 0 && c.y + c.r <= s[1], at + c.label + " on screen");
            }
            // no two controls overlap
            java.util.List<TouchModel.Control> all = new java.util.ArrayList<>(m.buttons);
            all.add(m.leftStick);
            all.add(m.rightStick);
            for (int i = 0; i < all.size(); i++)
                for (int j = i + 1; j < all.size(); j++) {
                    TouchModel.Control a = all.get(i), b = all.get(j);
                    if (a.box || b.box) continue;
                    check(Math.hypot(a.x - b.x, a.y - b.y) >= a.r + b.r, at + "overlap " + a.label + " " + b.label);
                }
            // both sticks and a button at once
            TouchModel.Control fire = find(m, "FIRE");
            TouchModel.Control l = m.leftStick, r = m.rightStick;
            m.down(1, l.x, l.y, 1000);
            m.down(2, r.x, r.y, 1000);
            m.down(3, fire.x, fire.y, 1000);
            m.move(1, l.x + 3 * l.r, l.y, 1010);          // far right: clamped
            m.move(2, r.x, r.y - 3 * r.r, 1010);          // far up
            TouchModel.State st = m.state(1020);
            check(st.lx == 32767 && st.ly == 0, at + "left stick right " + st.lx + "," + st.ly);
            check(st.rx == 0 && st.ry == 32767, at + "right stick up " + st.rx + "," + st.ry);
            check(st.analog == 1 << TouchModel.RT, at + "fire with sticks");
            m.move(1, l.x - 3 * l.r, l.y + 3 * l.r, 1030);
            st = m.state(1040);
            check(st.lx < -23000 && st.ly < -23000, at + "left stick down-left");
            m.move(1, l.x + 0.05f * l.r, l.y, 1050);
            check(m.state(1051).lx == 0, at + "dead zone");
            m.up(1, 1100);
            m.up(2, 1100);
            m.up(3, 1100);
            check(m.state(1101).equals(new TouchModel.State()), at + "all centred");
            // tapping the right stick clicks it for a moment
            m.down(1, r.x, r.y, 1500);
            check(m.state(1501).buttons == 0, at + "no click while down");
            m.up(1, 1600);
            check(m.state(1610).buttons == TouchModel.R3, at + "tap clicks");
            check(m.state(1600 + TouchModel.MIN_PRESS_MS).buttons == 0, at + "click ends");
            // a touch soon after a tap holds the click while the stick moves
            m.down(1, r.x, r.y, 1800);
            m.move(1, r.x, r.y + r.r, 1900);
            TouchModel.State held = m.state(2500);
            check(held.buttons == TouchModel.R3 && held.ry == -32767, at + "click held, stick back");
            m.up(1, 2600);
            check(m.state(2700).equals(new TouchModel.State()), at + "click released");
            // a later touch, a drag, and a long press are no click
            m.down(1, r.x, r.y, 4000);
            check(m.state(4001).buttons == 0, at + "late second touch");
            m.move(1, r.x + r.r, r.y, 4010);
            m.up(1, 4050);
            check(m.state(4060).buttons == 0, at + "drag is no tap");
            m.down(1, r.x, r.y, 4100);
            m.up(1, 4100 + TouchModel.TAP_MS + 1);
            check(m.state(4400).buttons == 0, at + "long press is no tap");
            // the left stick starts where the thumb lands
            m.down(1, l.x + 40, l.y - 40, 2000);
            check(m.state(2001).lx == 0 && m.state(2001).ly == 0, at + "floating centre");
            m.up(1, 2100);
            // a short tap is held for MIN_PRESS_MS
            TouchModel.Control pause = find(m, "PAUSE");
            m.down(1, pause.x, pause.y, 3000);
            m.up(1, 3010);
            check(m.state(3050).buttons == TouchModel.START, at + "tap held");
            check(m.state(3000 + TouchModel.MIN_PRESS_MS).buttons == 0, at + "tap ends");
            // sliding from fire to brake, and a drift into nowhere keeps fire
            TouchModel.Control brake = find(m, "BRAKE");
            m.down(1, fire.x, fire.y, 4000);
            m.move(1, fire.x, fire.y - 1.4f * fire.r, 4010);
            check((m.state(4020).analog & 1 << TouchModel.RT) != 0, at + "drift keeps fire");
            m.move(1, brake.x, brake.y, 4200);
            check(m.state(4210).analog == 1 << TouchModel.B, at + "slid to brake");
            m.cancelAll();
            // a quick roll from fire to brake keeps fire for its minimum time
            m.down(1, fire.x, fire.y, 5000);
            m.move(1, brake.x, brake.y, 5010);
            check(m.state(5020).analog == (1 << TouchModel.RT | 1 << TouchModel.B), at + "quick slide keeps fire");
            check(m.nextExpiry() == 5000 + TouchModel.MIN_PRESS_MS, at + "expiry");
            check(m.state(5100).analog == 1 << TouchModel.B, at + "quick slide ends");
            // two quick fingers on one button: the later press sets the end
            m.cancelAll();
            m.down(1, fire.x, fire.y, 5500);
            m.down(2, fire.x, fire.y, 5530);
            m.up(2, 5540);
            m.up(1, 5550);
            check(m.nextExpiry() == 5530 + TouchModel.MIN_PRESS_MS, at + "two taps keep the later end");
            // a finger never reported lifted does not block the stick for the next gesture
            m.cancelAll();
            m.down(1, l.x, l.y, 6000);
            m.move(1, l.x + l.r, l.y, 6010);
            m.forgetPointers();
            m.down(2, l.x, l.y, 6020);
            check(m.state(6030).lx == 0 && m.holding(l) != null, at + "orphan cleared");
            m.cancelAll();
            check(m.state(4050).equals(new TouchModel.State()), at + "cancel");
        }
        System.out.println(checks + " checks, " + failures + " failures");
        System.exit(failures == 0 ? 0 : 1);
    }
}
