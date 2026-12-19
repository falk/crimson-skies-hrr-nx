#include <switch.h>

#include <algorithm>
#include <cctype>
#include <mutex>

#include "cpu/x86_context.h"
#include "gpu/movies.h"
#include "kernel/kernel.h"
#include "movies_switch.h"

// BinkWait services audio and I/O and returns nonzero while the next frame is
// early. Let the workers run between polls. Bink still sets the presentation time.
void Switch_BinkWait(X86Context& ctx, uint8_t*) {
    if (ctx.eax) svcSleepThread(500'000);
}

// Horizon plays the original Bink frames without the Windows MP4 replacement.
namespace gpu::movies {

namespace {
// The original movies are all 640x480. Only remove matte from known widescreen
// clips. The maps, credits, rescue and unknown files keep their entire frame.
enum class Matte { None, Fixed, Enter, EnterExit, Hangar };
std::mutex g_lock;
uint32_t g_bink = 0;
Matte g_matte = Matte::None;

Matte MovieMatte(const char* path) {
    std::string name(path, strnlen(path, 260));
    name.erase(0, name.find_last_of("\\/:") + 1);
    for (char& c : name) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (name == "ax_navajo01.bik") return Matte::Enter;
    if (name == "sh_blur_fasslab.bik" || name == "ch_opening.bik") return Matte::EnterExit;
    if (name.starts_with("lc_in_pf_")) return Matte::Hangar;
    if (name.starts_with("lc_out_pf_") || name.starts_with("ax_blur_") || name.starts_with("ch_blur_") ||
        name.starts_with("lc_blur_") || name == "sh_blur_fassydead.bik" || name == "sh_opening.bik" ||
        name == "ch_kahnsclubfalling.bik" || name == "ss_farewell.bik" || name == "loadscreen.bik")
        return Matte::Fixed;
    return Matte::None;
}

int MatteRows() {
    std::lock_guard lock(g_lock);
    if (g_matte == Matte::None) return 0;
    if (g_matte == Matte::Fixed) return 60;
    // A few clips animate the matte. Stay inside its edges as it closes over
    // the first 15 frames and opens over the final 15. The hangar entries
    // end in another 8 frames of black. Use Bink time so fades never cause
    // a dark scene to be mistaken for a change in framing.
    int frame = int(kernel::R32(g_bink + 12)) - 1;
    int rows = std::clamp(frame - 3, 0, 12) * 5;
    if (g_matte == Matte::Enter) return rows;
    int left = int(kernel::R32(g_bink + 8)) - 1 - frame;
    if (g_matte == Matte::Hangar) left -= 8;
    return std::min(rows, std::clamp(left, 0, 15) * 4);
}
}  // namespace

void Opened(uint32_t bink, const char* path) {
    std::lock_guard lock(g_lock);
    g_bink = bink;
    g_matte = kernel::R32(bink) == 640 && kernel::R32(bink + 4) == 480 ? MovieMatte(path) : Matte::None;
}

void Closed(uint32_t bink) {
    std::lock_guard lock(g_lock);
    if (g_bink == bink) {
        g_bink = 0;
        g_matte = Matte::None;
    }
}

float FitPicture(Vertex (&quad)[4]) {
    // At 16:9 the central 640x360 fills the screen with square pixels.
    // Keep any narrower black strips that frame the actual ~1.85:1 picture.
    int rows = MatteRows();
    float inset = (quad[2].v - quad[0].v) * (float(rows) / 480.0f);
    quad[0].v += inset;
    quad[1].v += inset;
    quad[2].v -= inset;
    quad[3].v -= inset;
    return 640.0f / float(480 - 2 * rows);
}

bool IsMovie(uint32_t, uint32_t) { return false; }
bool Take(uint32_t, Frame&) { return false; }
uint32_t Shown() { return 0; }

}  // namespace gpu::movies
