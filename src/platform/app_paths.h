#pragma once

// Paths the player picked (files, folders, Android content:// URIs) and iOS app folders.

#include <string>
#include <string_view>

namespace gt3r::platform {

// File name part of a path ("Car.kn5" for "C:\Mods\Car.kn5"); for a content:// URI the last
// decoded segment of its document id.
std::string path_file_name(std::string_view path);

// iOS: `path` moved into the app folder of `data_dir`. Each install of an iOS app gets its own
// folder (/var/mobile/Containers/Data/Application/<UUID>/), so a path saved by an earlier install
// names a folder that no longer exists; the rest of it (Documents/...) is the same file now.
// `path` unchanged when either is not in such a folder, or both are in the same one.
// Only for files of the app's own folder: another app's folder (a browser's downloads) is
// found again through the file's bookmark, never by moving its path into this one.
std::string rebase_app_container_path(std::string_view path, std::string_view data_dir);

// iOS: `a` and `b` are in the same app's folder (/var/mobile/Containers/Data/Application/<UUID>/,
// with or without /private in front). False when either is in no app folder.
bool same_app_container(std::string_view a, std::string_view b);

} // namespace gt3r::platform
