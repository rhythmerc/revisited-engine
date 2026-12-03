#pragma once

// iOS: files (and the music folder) the player keeps outside the app (iCloud Drive, On My iPhone,
// other file providers) are read where they are, never copied (a disc image is 3.9 GB). The
// system's document picker hands the app a security-scoped URL: readable only after
// startAccessingSecurityScopedResource, and only in this run (a folder's with everything in
// it). A bookmark of it (kept in the app's user defaults, keyed by the path) gives the access
// back in later runs. Files in the app's own folder (the user data folder, Documents) need
// neither.

#include "base/config.h"

#include <SDL3/SDL_dialog.h>

#include <functional>
#include <string>

struct SDL_Window;

namespace gt3r::platform {

// iOS: the system's document picker over `window`, opening one file in place. `filters` as for
// SDL_ShowOpenFileDialog ("*" = any file). `done` gets the file's path, already readable, or ""
// when cancelled, on the main thread. False (and `done` never called) without a UIKit window,
// and elsewhere: SDL has no file dialog on iOS.
bool show_document_picker(SDL_Window* window, const SDL_DialogFileFilter* filters, int count,
                          std::function<void(std::string path)> done);
// iOS: the same for one folder (the music folder, read where it is).
bool show_folder_picker(SDL_Window* window, std::function<void(std::string path)> done);

// iOS: makes a folder kept in `cfg` readable before it is opened: a picked folder gets its access
// back from its bookmark (also one in another app's folder), a folder that moved since is
// followed, and a folder of this app's own from an earlier install is moved to this one's
// (rebase_app_container_path). True when the path in `cfg` changed (for the caller to save).
// No-op elsewhere.
bool restore_folder_access(IniDocument& cfg, const char* section, const char* key, const std::string& data_dir);

} // namespace gt3r::platform
