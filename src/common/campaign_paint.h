#pragma once
// Finer paint for the campaign planes (campaign_build.h): pictures of four times the size that the port draws in place of
// the planes' own 256 x 256 skins, as a texture pack does. The game's own campaign planes have 512 x 512.
//
// They come from a plain enlargement or from Real-ESRGAN (ai_movies.cpp); the steps after it are the same. The upscaler
// brightens reds and draws cracks and specks that are not there, so the broad colours are put back. And three paints have
// the Fortune Hunters' hand of cards, too small to come out well: it is drawn anew from the Devastator's, the same drawing
// three times as large.
#include <string>
#include <vector>

#include "campaign_files.h"

namespace campaign {

constexpr int kPaintScale = 4;

struct Paint {
    std::string name;  // lower case, without .tga
    Bytes texture;     // as in the plane's file
    int skin;          // which of the paints this one wears: itself, or for a wreck its plane's
};
struct Paints {
    std::vector<Paint> paints;
    Picture cards;  // the part of the Devastator's paint around its cards
};
// disc: the game's airplanes.zip; made: the one with the planes in it
Paints FindPaints(const Bytes& disc, const Bytes& made);

Picture Enlarge(const Picture& picture);  // plain, a little sharpened
// the enlarged ones: four times as large, by the upscaler or by Enlarge
Picture FinishPaint(const Paint& paint, const Picture& enlarged, const Picture& cards, const Picture& enlarged_cards);
// a wreck wears its plane's paint; its alpha says how strongly it reflects and is only enlarged
Picture WreckPaint(const Paint& wreck, Picture finished);

}  // namespace campaign
