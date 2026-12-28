#include "game/standings.h"
#include "app/landscape.h"
#include <algorithm>
#include <cmath>

namespace tt::game {
using gt3r::Color;
using gt3r::UiRect;

UiRect draw_standings(gt3r::Ui& ui, const std::string& title, const std::string& course, const std::vector<Standing>& rows,
                      const std::string& note, const std::string& button) {
    const auto& p = ui.palette();
    const auto safe = ui.safe();
    const int columns = rows.size() > 12 ? 2 : 1, lines = std::max(1, (int(rows.size()) + columns - 1) / columns);
    constexpr float head = 38, foot = 50;
    const float pitch = std::floor(std::clamp((safe.h - 16 - head - foot) / float(lines), 16.f, 30.f));
    const float w = std::min(safe.w - 16, columns == 2 ? 860.f : 540.f), h = head + foot + pitch * float(lines);
    const float x = safe.x + (safe.w - w) / 2, y = safe.y + std::max(0.f, (safe.h - h) / 2), column = w / float(columns);
    const float em = std::min(15.f, pitch * .72f);
    ui.fill(0, 0, ui.width(), ui.height(), Color{0, 0, 0, 150});
    ui.fill(x, y, w, h, p.paper);
    ui.gradient({x, y, w, head}, p.chrome, p.panel);
    ui.label({x + 10, y, w * .47f, head}, title, 20, p.ink, 0, gt3r::FontFace::Title);
    ui.label({x + w * .48f, y, w * .52f - 10, head}, course, 15, p.ink, 1);
    for (size_t i = 0; i < rows.size(); ++i) {
        const auto& row = rows[i];
        const UiRect box{x + column * float(int(i) / lines), y + head + pitch * float(int(i) % lines), column, pitch};
        if (row.ours) ui.gradient(box, p.select, p.select_end);
        else if (int(i) % lines % 2) ui.fill(box.x, box.y, box.w, box.h, Color{255, 255, 255, 10});
        const Color color = row.ours ? p.ink : p.text;
        ui.label({box.x + 6, box.y, 22, pitch}, std::to_string(row.place), em, color, 1);
        ui.label({box.x + 38, box.y, column - 38 - 92, pitch}, row.name, em, color);
        ui.label({box.right() - 90, box.y, 82, pitch}, row.time, em, color, 1);
    }
    if (columns == 2) ui.fill(x + column, y + head, 1, pitch * float(lines), p.dark);
    const float at = y + head + pitch * float(lines);
    ui.fill(x, at, w, foot, p.dark);
    if (!note.empty()) ui.label({x + 10, at, button.empty() ? w - 20 : w - 186, foot}, note, 14, p.ink);
    if (button.empty()) return {};
    const UiRect place{x + w - 170, at + 5, 164, foot - 10};
    gt3r::menu_button(ui, place, button, true, true);
    return place;
}
} // namespace tt::game
