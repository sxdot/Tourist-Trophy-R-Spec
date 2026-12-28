#pragma once

#include "gt4r/menu/project.h"
#include "gt4r/menu/runtime.h"
#include "tt/mod_course.h"

namespace tt::studio {
// TT popups share pictures with their open parent. In particular, the
// ChallengePopup pack has just button slices. ChallengeRoot supplies the
// per-course marks and maps. Use the same lookup during initialization
// (the popup may not yet have been pushed) and during drawing.
inline const gt3r::Tex1::Image* picture(gt4r::menu::Runtime* runtime, gt4r::menu::Project& project,
                                       const std::string& page, const std::string& path) {
    if (auto* image = project.image(page, path)) return image;
    if (!runtime || path.empty()) return nullptr;
    const auto& stack = runtime->open_pages();
    auto end = stack.end();
    for (auto i = stack.begin(); i != stack.end(); ++i) {
        if ((*i)->name == page && runtime->project_of(**i) == &project) end = i;
    }
    while (end != stack.begin()) {
        const auto& parent = **--end;
        if (runtime->project_of(parent) == &project)
            if (auto* image = project.image(parent.name, path)) return image;
    }
    return mods::course_picture(*runtime, project, path); // (a mod course's: no pack has it)
}
} // namespace tt::studio
