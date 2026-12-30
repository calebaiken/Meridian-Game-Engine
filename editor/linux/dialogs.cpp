#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "editor/platform.hpp"
#include "engine/files.hpp"
#include <SDL_error.h>
#include <SDL_events.h>
#include <SDL_keyboard.h>
#include <SDL_messagebox.h>
#include <SDL_timer.h>
#include <SDL_video.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <spawn.h>
#include <stdexcept>
#include <sys/mman.h>
#include <sys/wait.h>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace meridian::desktop {
namespace {
// Ubuntu's system executables only. No PATH search, shell or command string.
constexpr const char* chooser = "/usr/bin/zenity";
constexpr const char* opener = "/usr/bin/gio";

// GTK owns its own window. Keep delayed shortcuts, typing and drops from
// reaching the editor underneath. Releases, focus and close events still go
// to the host, as do all events targeted at other windows.
int SDLCALL duringChooser(void* data, SDL_Event* event) {
    const auto id = *static_cast<const Uint32*>(data);
    switch (event->type) {
    case SDL_KEYDOWN:
        return event->key.windowID != id;
    case SDL_TEXTINPUT:
        return event->text.windowID != id;
    case SDL_TEXTEDITING:
        return event->edit.windowID != id;
    case SDL_TEXTEDITING_EXT:
        if (event->editExt.windowID != id)
            return 1;
        SDL_free(event->editExt.text);
        return 0;
    case SDL_MOUSEBUTTONDOWN:
        return event->button.windowID != id;
    case SDL_MOUSEWHEEL:
        return event->wheel.windowID != id;
    case SDL_DROPFILE:
    case SDL_DROPTEXT:
        if (event->drop.windowID != id)
            return 1;
        SDL_free(event->drop.file);
        return 0;
    default:
        return 1;
    }
}

int run(std::vector<std::string> args, int output = -1, NativeWindow modal = nullptr) {
    std::vector<char*> argv;
    for (auto& arg : args)
        argv.push_back(arg.data());
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    if (const int rc = posix_spawn_file_actions_init(&actions))
        throw std::system_error(rc, std::generic_category(), "Cannot prepare desktop dialog");
    int rc = 0;
    if (output >= 0)
        rc = posix_spawn_file_actions_adddup2(&actions, output, STDOUT_FILENO);
    if (!rc)
        rc = posix_spawn_file_actions_addclosefrom_np(&actions, 3);
    pid_t child{};
    if (!rc)
        rc = posix_spawn(&child, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (rc == ENOENT)
        throw std::runtime_error(args.front() == chooser ? "Install zenity to choose files and folders."
                                                         : "Install libglib2.0-bin to open folders.");
    if (rc)
        throw std::system_error(rc, std::generic_category(), "Cannot start " + args.front());

    // Keep the compositor responsive while the modal is open. The host will
    // dispatch queued events after the caller leaves the current ImGui frame.
    int status = 0;
    Uint32 id = modal ? SDL_GetWindowID(modal) : 0;
    for (;;) {
        const auto pid = waitpid(child, &status, WNOHANG);
        if (pid < 0 && errno != EINTR)
            throw std::system_error(errno, std::generic_category(), "Cannot wait for desktop dialog");
        SDL_PumpEvents();
        if (id)
            SDL_FilterEvents(duringChooser, &id);
        if (pid == child)
            break;
        SDL_Delay(20);
    }
    if (!WIFEXITED(status))
        throw std::runtime_error("The desktop dialog stopped unexpectedly.");
    return WEXITSTATUS(status);
}

std::string selectPath(NativeWindow owner, std::vector<std::string> args) {
    // An anonymous descriptor avoids a temporary file and a blocking read on
    // an inherited pipe if the desktop service starts another process.
    linux_files::Descriptor result(memfd_create("meridian-chooser", MFD_CLOEXEC));
    if (result.fd < 0)
        throw std::system_error(errno, std::generic_category(), "Cannot receive the selected path");
    const int code = run(std::move(args), result.fd, owner);
    if (code == 1)
        return {};
    if (code)
        throw std::runtime_error("Zenity could not open the file chooser. Check the desktop session.");
    // Zenity emits one absolute local filename followed by a single newline.
    // Retain spaces and reject ambiguous multi-line results.
    std::array<char, PATH_MAX + 1> bytes{};
    ssize_t n;
    do {
        n = pread(result.fd, bytes.data(), bytes.size(), 0);
    } while (n < 0 && errno == EINTR);
    if (n < 2 || n > PATH_MAX || bytes[n - 1] != '\n')
        throw std::runtime_error("The chooser did not return one local file path.");
    std::string path(bytes.data(), size_t(n - 1));
    if (path.find_first_of("\r\n") != path.npos || !nativePath(path).is_absolute())
        throw std::runtime_error("Select a local path without line breaks.");
    return path;
}
} // namespace

bool minimized(NativeWindow window) noexcept {
    return (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) != 0;
}
bool focused(NativeWindow window) noexcept {
    return SDL_GetKeyboardFocus() == window;
}
uint64_t milliseconds() noexcept {
    return SDL_GetTicks64();
}

Decision confirm(NativeWindow owner, const char* question, const char* accept, bool allowDiscard) {
    constexpr Uint32 escape = SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT;
    constexpr Uint32 enter = SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT;
    const SDL_MessageBoxButtonData buttons[] = {
        {allowDiscard ? escape : escape | enter, int(Decision::Cancel), "Cancel"},
        {allowDiscard ? enter : 0u, int(Decision::Accept), accept},
        {0, int(Decision::Discard), "Discard"}};
    const SDL_MessageBoxData dialog{SDL_MESSAGEBOX_WARNING, owner,   "Meridian", question,
                                    allowDiscard ? 3 : 2,   buttons, nullptr};
    int selected = -1;
    if (SDL_ShowMessageBox(&dialog, &selected) < 0)
        throw std::runtime_error(std::string("Cannot confirm this action. ") + SDL_GetError());
    if (selected == int(Decision::Accept))
        return Decision::Accept;
    if (allowDiscard && selected == int(Decision::Discard))
        return Decision::Discard;
    return Decision::Cancel;
}

std::string chooseFile(NativeWindow owner, bool save, FileFilter filter) {
    std::string patterns = filter.patterns;
    std::replace(patterns.begin(), patterns.end(), ';', ' ');
    std::vector<std::string> args{chooser,
                                  "--file-selection",
                                  "--modal",
                                  std::string(save ? "--title=Save " : "--title=Open ") + filter.label,
                                  std::string("--file-filter=") + filter.label + " | " + patterns,
                                  "--file-filter=All files | *"};
    if (save)
        args.emplace_back("--save");
    auto selected = selectPath(owner, std::move(args));
    if (selected.empty())
        return {};
    auto file = localFile(selected);
    if (!save) {
        if (!fs::is_regular_file(file))
            throw std::runtime_error("Choose an existing regular file.");
        return utf8(file.native());
    }

    // Zenity 4 ignores --confirm-overwrite. Confirm the final destination,
    // including the suffix supplied by the editor when none was entered.
    if (!file.has_filename() || fs::is_directory(file))
        throw std::runtime_error("Choose a filename inside the destination folder.");
    if (filter.extension && !file.has_extension())
        file.replace_extension(filter.extension);
    if (!fs::is_directory(file.parent_path()))
        throw std::runtime_error("Choose an existing destination folder.");
    const auto status = fs::symlink_status(file);
    if (fs::exists(status)) {
        if (!fs::is_regular_file(status))
            throw std::runtime_error("Choose a regular file to replace or a new filename.");
        const auto question = "Replace the existing file?\n\n" + utf8(file.native());
        if (confirm(owner, question.c_str(), "Replace") != Decision::Accept)
            return {};
    }
    return utf8(file.native());
}

std::string chooseFolder(NativeWindow owner, const std::string& parent) {
    std::vector<std::string> args{chooser, "--file-selection", "--directory", "--modal",
                                  "--title=Choose where to create the project folder"};
    if (!parent.empty()) {
        const auto initial = localFile(parent);
        std::error_code ec;
        if (fs::is_directory(initial, ec))
            args.push_back("--filename=" + utf8(initial.native()));
    }
    auto selected = selectPath(owner, std::move(args));
    if (selected.empty())
        return {};
    const auto folder = localFile(selected);
    if (!fs::is_directory(folder))
        throw std::runtime_error("Choose an existing project parent folder.");
    return utf8(folder.native());
}

void openFolder(NativeWindow owner, const std::string& path) {
    const auto folder = localFile(path);
    std::error_code ec;
    if (!owner || !fs::is_directory(fs::symlink_status(folder, ec)) ||
        run({opener, "open", utf8(folder.native())}))
        throw std::runtime_error("Cannot open the folder. Check its location.");
}
} // namespace meridian::desktop
