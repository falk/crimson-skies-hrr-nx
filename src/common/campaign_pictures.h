#pragma once
// The pictures and the shine of the campaign planes (campaign_build.h).
//
// The game's own campaign planes use the material Model_Damage_Bump_Env: a second texture, named with ~n, says which way
// each spot faces (red, green, blue) and how matte it is (alpha), so panel lines catch the light and edges reflect more. The
// downloads have the plainer Model_Damage_Env. A mesh needs three things for the better one: its number, the fourth
// texture's name, and for each vertex the directions of the texture's axes and its normal.
#include <map>
#include <string>
#include <vector>

#include "campaign_files.h"

namespace campaign {

struct Box {
    int x0, y0, x1, y1;
};
using Pictures = std::map<std::string, Picture>;  // the hangar's, lower case name without .tga

std::string SurfaceName(const std::string& skin);
Bytes Polish(const Bytes& model, const std::string& skin);  // every plain mesh that wears this skin
Picture Surface(const Picture& skin, int w, int h, const std::vector<Box>& dull);

// the plane as on the upgrade screen, on a clear picture as large as the plane
struct View {
    double yaw, pitch, scale;
    Vec middle;
};
Picture DrawPlane(const Bytes& model, const std::map<std::string, Picture>& skins, const View& view);

struct Bars {  // the planes of the game whose bars for armour, speed and weapon it borrows
    const char* plane[3];
};
Picture Sign(const Pictures& stock, const std::string& name, const Bars& bars, bool upgraded);
Picture UpgradePage(const Pictures& stock, const std::string& name, const Bars& bars, bool upgraded, const Picture& plane);

}  // namespace campaign
