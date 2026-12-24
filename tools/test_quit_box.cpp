// The quit box's controller rules (src/common/quit_box_logic.h), without the game.
// From a Visual Studio prompt at the repository root:
//   cl /std:c++20 /EHsc /nologo /I sdk\runtime /I src\common tools\test_quit_box.cpp /Fe:test_quit_box.exe
#include <cstdio>

#include "quit_box_logic.h"

using namespace quit_box;

static int g_failed = 0;
#define CHECK(x) \
    do { \
        if (!(x)) std::printf("FAIL line %d: %s\n", __LINE__, #x), g_failed++; \
    } while (0)

static input::Pad Make(uint16_t buttons = 0, uint8_t a = 0, uint8_t b = 0, int16_t lx = 0) {
    input::Pad p;
    p.connected = true;
    p.buttons = buttons;
    p.analog[0] = a;
    p.analog[1] = b;
    p.lx = lx;
    return p;
}

static input::Pad Poll(Logic& q, input::Pad p, int64_t now, int port = 0) {
    q.Filter(port, p, now);
    return p;
}

int main() {
    const uint16_t chord = kStart | kBack;
    {  // nothing happens to ordinary input
        Logic q;
        input::Pad p = Poll(q, Make(kStart, 255, 0, 30000), 0);
        CHECK(!q.open && p.buttons == kStart && p.analog[0] == 255 && p.lx == 30000);
    }
    {  // the chord reaches the game until the hold time, then the box opens and the pad reads neutral
        Logic q;
        CHECK(Poll(q, Make(chord), 0).buttons == chord && !q.open);
        CHECK(Poll(q, Make(chord), kHoldMs - 1).buttons == chord && !q.open);
        CHECK(Poll(q, Make(chord), kHoldMs).buttons == 0 && q.open && !q.yes);
    }
    {  // letting go restarts the hold
        Logic q;
        Poll(q, Make(chord), 0);
        Poll(q, Make(kStart), 1000);
        Poll(q, Make(chord), 1500);
        Poll(q, Make(chord), 2500);
        CHECK(!q.open);
    }
    {  // A on the default (No) closes, and that A stays from the game until released
        Logic q;
        q.Open();
        CHECK(Poll(q, Make(0, 255), 10).analog[0] == 0);
        CHECK(!q.open && !q.confirmed);
        CHECK(Poll(q, Make(0, 255), 20).analog[0] == 0);
        CHECK(Poll(q, Make(), 30).analog[0] == 0);
        CHECK(Poll(q, Make(0, 255), 40).analog[0] == 255);
    }
    {  // d-pad left picks Yes, A confirms
        Logic q;
        Poll(q, Make(), 0);
        q.Open();
        Poll(q, Make(kDpadLeft), 10);
        CHECK(q.yes);
        Poll(q, Make(), 20);
        Poll(q, Make(0, 255), 30);
        CHECK(q.confirmed);
    }
    {  // the stick picks too; B closes
        Logic q;
        q.Open();
        Poll(q, Make(0, 0, 0, -30000), 10);
        CHECK(q.yes);
        Poll(q, Make(0, 0, 0, 30000), 20);
        CHECK(!q.yes);
        Poll(q, Make(0, 0, 255), 30);
        CHECK(!q.open && !q.confirmed);
    }
    {  // an A already held when the box opens doesn't answer it
        Logic q;
        Poll(q, Make(0, 255), 0);
        q.Open();
        Poll(q, Make(0, 255), 10);
        CHECK(q.open && !q.confirmed);
    }
    {  // the chord still held after closing doesn't open the box again
        Logic q;
        Poll(q, Make(chord), 0);
        Poll(q, Make(chord), kHoldMs);
        q.Close();
        Poll(q, Make(chord), 3 * kHoldMs);
        CHECK(!q.open);
    }
    {  // only what was held at closing is kept back, for as long as it is held
        Logic q;
        q.Open();
        q.Close();
        input::Pad held = Make();
        held.analog[7] = 255;
        CHECK(Poll(q, held, 200).analog[7] == 0);
        CHECK(Poll(q, held, 216).analog[7] == 0);  // the second and last poll that captures
        held.analog[0] = 255;
        held.lx = 30000;
        input::Pad out = Poll(q, held, 9000);
        CHECK(out.analog[7] == 0 && out.analog[0] == 255 && out.lx == 30000);
        Poll(q, Make(), 9010);
        CHECK(Poll(q, held, 9020).analog[7] == 255);
    }
    {  // closed by the controller: a key the keyboard adds only on the next poll is kept back too
        Logic q;
        q.Open();
        Poll(q, Make(0, 0, 255), 10);
        CHECK(!q.open);
        CHECK(Poll(q, Make(kStart), 20).buttons == 0);
        CHECK(Poll(q, Make(kStart), 30).buttons == 0);
        Poll(q, Make(), 40);
        CHECK(Poll(q, Make(kStart), 50).buttons == kStart);
    }
    {  // keyboard Back + Start: it reads neutral while the box is open and on the closing poll, still held after
        Logic q;
        Poll(q, Make(chord), 0);
        Poll(q, Make(chord), kHoldMs);
        Poll(q, Make(), kHoldMs + 10);  // kbm stands aside
        q.Close();
        Poll(q, Make(chord), kHoldMs + 20);
        Poll(q, Make(chord), kHoldMs + 30);
        Poll(q, Make(chord), 3 * kHoldMs);
        CHECK(!q.open);
    }
    {  // the same with a box opened by key, the keyboard chord never seen while it was open
        Logic q;
        q.Open();
        Poll(q, Make(), 0);
        q.Close();
        Poll(q, Make(chord), 10);
        Poll(q, Make(chord), 20);
        Poll(q, Make(chord), 3 * kHoldMs);
        CHECK(!q.open);
    }
    {  // a chord held while the box was open (Ctrl + Alt) doesn't reopen it after closing
        Logic q;
        q.Open();
        Poll(q, Make(chord), 0);
        Poll(q, Make(chord), kHoldMs);
        q.Close();
        Poll(q, Make(chord), 2 * kHoldMs);
        CHECK(!q.open);
    }
    {  // unplugging forgets a hold in progress
        Logic q;
        Poll(q, Make(chord), 0);
        Poll(q, input::Pad{}, 100);
        Poll(q, Make(chord), 2 * kHoldMs);
        CHECK(!q.open);
    }
    {  // an unplugged port is left alone
        Logic q;
        q.Open();
        input::Pad none;
        q.Filter(1, none, 0);
        CHECK(!none.connected && q.open);
    }
    {  // Ctrl + Alt: 3 s, once per hold
        Logic q;
        q.Keys(true, 0);
        q.Keys(true, kKeyHoldMs - 1);
        CHECK(!q.open);
        q.Keys(true, kKeyHoldMs);
        CHECK(q.open && !q.yes);
        q.Close();
        q.Keys(true, 3 * kKeyHoldMs);
        CHECK(!q.open);
        q.Keys(false, 3 * kKeyHoldMs + 10);
        q.Keys(true, 4 * kKeyHoldMs);
        q.Keys(false, 4 * kKeyHoldMs + 100);
        q.Keys(true, 4 * kKeyHoldMs + 200);
        q.Keys(true, 5 * kKeyHoldMs);
        CHECK(!q.open);  // letting go restarts the hold
    }
    {  // a poll under way as Ctrl + Alt opens the box, flight keys in it, answers nothing
        Logic q;
        Poll(q, Make(), 0);
        q.Keys(true, 0);
        q.Keys(true, kKeyHoldMs);
        Poll(q, Make(0, 255, 0, -30000), kKeyHoldMs + 1);
        CHECK(q.open && !q.yes && !q.confirmed);
        Poll(q, Make(), kKeyHoldMs + 20);
        Poll(q, Make(0, 255), kKeyHoldMs + 40);
        CHECK(!q.open && !q.confirmed);
    }
    std::printf(g_failed ? "%d checks failed\n" : "all checks passed\n", g_failed);
    return g_failed != 0;
}
