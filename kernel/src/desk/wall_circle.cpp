// ЫвакОС - круг на обоях под отпущенными круглыми часами (см. ui/circlefind.hpp).
// Обои лежат в настоящих пикселях каждого экрана, виджеты живут в точках: тут перевод.
#include "applist.hpp"
#include "../ui/circlefind.hpp"
#include "../framebuffer.hpp"

namespace yvak::desk {
namespace {
// В точках: насколько далеко от места броска искать центр и какие круги годятся.
constexpr int REACH = 48, MIN_R = 34, MAX_R = 220;
}

bool wallCircleAt(Point at, Rect& out) {
    const Surface* wall = wallpaperSurface();
    int o = fb::outputAt(at.x, at.y);
    if (!wall || !wall->px || o < 0) return false;
    const auto& cfg = fb::output(o)->config;
    fb::OutputPixels area = fb::outputPixels(o);
    int k = imax(1, area.k);
    CircleSearch q{ area.x + (at.x - cfg.x) * k, area.y + (at.y - cfg.y) * k, REACH * k, MIN_R * k, MAX_R * k };
    auto px = [wall](int x, int y) { return wall->row(y)[x]; };
    CircleHit hit;
    if (!findCircle(px, wall->w, wall->h, q, hit)) return false;
    int cx = cfg.x + (hit.x - area.x) / k, cy = cfg.y + (hit.y - area.y) / k, r = hit.r / k;
    out = Rect(cx - r, cy - r, 2 * r, 2 * r);
    return true;
}
}
