#include "platform/app_paths.h"

namespace gt3r::platform {

namespace {

bool is_sep(char c) { return c == '/' || c == '\\'; }

bool is_uri(std::string_view p) { return p.find("://") != std::string_view::npos; }

// The iOS app folder part of `p`, "/Containers/Data/Application/<UUID>", as [begin, end); both
// npos when `p` is in no app folder. What comes before it differs for the same folder: the
// system reports /private/var/... and /var/... alike.
struct AppContainer {
    size_t begin = std::string_view::npos, end = std::string_view::npos;
};
AppContainer app_container(std::string_view p) {
    static constexpr std::string_view kMarker = "/Containers/Data/Application/";
    const size_t at = p.find(kMarker);
    if (at == std::string_view::npos) return {};
    const size_t end = p.find('/', at + kMarker.size());
    if (end == std::string_view::npos || end == at + kMarker.size()) return {};
    return {at, end};
}

} // namespace

std::string path_file_name(std::string_view path) {
    while (!path.empty() && is_sep(path.back())) path.remove_suffix(1);
    size_t cut = path.find_last_of("/\\");
    std::string_view name = cut == std::string_view::npos ? path : path.substr(cut + 1);
    if (is_uri(path)) {
        // content://.../document/primary%3AMods%2FCar.kn5: keep the last decoded segment.
        size_t enc = name.rfind("%2F");
        if (enc != std::string_view::npos) name = name.substr(enc + 3);
    }
    return std::string(name);
}

std::string rebase_app_container_path(std::string_view path, std::string_view data_dir) {
    // Up to the end of the <UUID> part; the current folder is written the way data_dir has it.
    const AppContainer p = app_container(path), d = app_container(data_dir);
    if (p.end == std::string_view::npos || d.end == std::string_view::npos) return std::string(path);
    std::string out(data_dir.substr(0, d.end));
    out += path.substr(p.end);
    return out;
}

bool same_app_container(std::string_view a, std::string_view b) {
    const AppContainer ca = app_container(a), cb = app_container(b);
    return ca.end != std::string_view::npos && cb.end != std::string_view::npos &&
           a.substr(ca.begin, ca.end - ca.begin) == b.substr(cb.begin, cb.end - cb.begin);
}

} // namespace gt3r::platform
