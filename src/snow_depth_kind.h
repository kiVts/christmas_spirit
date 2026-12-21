// Christmas Spirit: what the numbers in the game's depth buffer mean. The game stores how far forward a point is; shader mods
// that bend the world (Opal and the shaders made from it) store how far away it is. No GL here: the caller has the text.
#pragma once
#include <cctype>
#include <string>
#include <string_view>

namespace xmas {

// GLSL without its comments (each becomes a space).
inline std::string without_comments(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size();) {
        if (text.substr(i, 2) == "//") {
            i = text.find('\n', i);
            if (i == std::string_view::npos) break;
        } else if (text.substr(i, 2) == "/*") {
            i = text.find("*/", i + 2);
            if (i == std::string_view::npos) break;
            i += 2, out += ' ';
        } else {
            out += text[i++];
        }
    }
    return out;
}

// Whether a surface shader (its fragment part) writes distances. Opal does while its world curvature is on; that is the
// first definition of the switch: its settings file comes first, its own default only counts where nothing was set.
inline bool stores_distance(std::string_view fragment_shader)
{
    if (fragment_shader.find("perspectiveFgDepth") == std::string_view::npos) return false; // (the game's own: most often)
    const std::string text = without_comments(fragment_shader);
    static constexpr std::string_view kSwitch = "Enable_World_Curvature";
    for (size_t at = text.find("#define"); at != std::string::npos; at = text.find("#define", at + 1)) {
        size_t i = at + 7;
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        if (text.compare(i, kSwitch.size(), kSwitch) != 0) continue;
        i += kSwitch.size();
        if (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_')) continue;
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        return i < text.size() && text[i] >= '1' && text[i] <= '9';
    }
    return false;
}

} // namespace xmas
