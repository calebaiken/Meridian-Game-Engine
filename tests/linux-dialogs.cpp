// Exercise the real descriptor and argv boundary without a desktop session.
// Link with --wrap=posix_spawn and --wrap=SDL_ShowMessageBox. Each simulated
// chooser response comes from a child instance of this executable.
#include "editor/platform.hpp"
#include <SDL.h>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <spawn.h>
#include <stdexcept>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace meridian::desktop;
constexpr FileFilter image{"Image files", "*.png;*.jpg", "png"};
int checks = 0;
void expect(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
    ++checks;
}
void rejects(auto test, std::string_view contains = {}) {
    try {
        test();
    } catch (const std::exception& e) {
        if (std::string_view(e.what()).find(contains) == std::string_view::npos)
            throw;
        ++checks;
        return;
    }
    throw std::runtime_error("An unsafe or failed action was accepted");
}
struct Stub {
    int spawnError = 0, exitCode = 0, button = -1, prompts = 0, launches = 0;
    bool promptError = false;
    SDL_Window* owner = nullptr;
    std::string output, program, question, escape, enter;
    std::vector<std::string> argv, labels;
    bool argument(const std::string& value) const {
        return std::find(argv.begin(), argv.end(), value) != argv.end();
    }
} stub;

struct Scratch {
    fs::path root, folder, imageFile, link;
    Scratch() {
        auto pattern = (fs::temp_directory_path() / "meridian-dialog-XXXXXX").native();
        if (!::mkdtemp(pattern.data()))
            throw std::runtime_error("Cannot create test directory");
        root = pattern;
        folder = root / "Ω's $(literal) ; --save";
        imageFile = folder / "test image β.png";
        link = folder / "alias.png";
    }
    ~Scratch() {
        std::error_code ec;
        for (auto& item : {link, imageFile, folder, root})
            fs::remove(item, ec);
    }
};
} // namespace

extern "C" int __real_posix_spawn(pid_t*, const char*, const posix_spawn_file_actions_t*,
                                  const posix_spawnattr_t*, char* const[], char* const[]);
extern "C" int __wrap_posix_spawn(pid_t* pid, const char* program, const posix_spawn_file_actions_t* actions,
                                  const posix_spawnattr_t* attr, char* const argv[], char* const envp[]) {
    ++stub.launches;
    stub.program = program;
    stub.argv.clear();
    for (size_t i = 0; argv[i]; ++i)
        stub.argv.emplace_back(argv[i]);
    if (stub.spawnError)
        return stub.spawnError;
    char name[] = "test-linux-dialogs", mode[] = "--reply";
    auto code = std::to_string(stub.exitCode);
    char* child[] = {name, mode, code.data(), stub.output.data(), nullptr};
    return __real_posix_spawn(pid, "/proc/self/exe", actions, attr, child, envp);
}

extern "C" int SDLCALL __wrap_SDL_ShowMessageBox(const SDL_MessageBoxData* dialog, int* selected) {
    ++stub.prompts;
    stub.owner = dialog->window;
    stub.question = dialog->message;
    stub.labels.clear();
    stub.enter.clear();
    stub.escape.clear();
    for (int i = 0; i < dialog->numbuttons; ++i) {
        const auto& b = dialog->buttons[i];
        stub.labels.emplace_back(b.text);
        if (b.flags & SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT)
            stub.enter = b.text;
        if (b.flags & SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT)
            stub.escape = b.text;
    }
    if (stub.promptError)
        return SDL_SetError("Fixture cannot display a prompt");
    *selected = stub.button;
    return 0;
}

namespace {
void files(SDL_Window* window) {
    Scratch files;
    expect(fs::create_directory(files.folder), "Create the Unicode folder");
    std::ofstream(files.imageFile) << "original";
    fs::create_symlink(files.imageFile, files.link);
    stub.output = files.imageFile.native() + "\n";
    expect(chooseFile(window, false, image) == files.imageFile.native(), "Open an existing Unicode file");
    expect(stub.program == "/usr/bin/zenity" && !stub.argv.empty() && stub.argv.front() == stub.program &&
               stub.argument("--file-selection") && !stub.argument("--save") &&
               stub.argument("--file-filter=Image files | *.png *.jpg") && !stub.prompts,
           "Open uses one complete filter argument");
    stub.output = files.folder.native() + "\n";
    expect(chooseFolder(window, files.folder.native()) == files.folder.native() &&
               stub.argument("--directory") && stub.argument("--filename=" + files.folder.native()) &&
               !stub.argument("--save"),
           "A literal parent path remains one argument even with quotes and option-like text");
    stub.output.clear();
    openFolder(window, files.folder.native());
    expect(stub.program == "/usr/bin/gio" &&
               stub.argv == std::vector<std::string>{stub.program, "open", files.folder.native()},
           "Open folder only dispatches the exact local directory");
    const auto launches = stub.launches;
    rejects([&] { openFolder(window, files.imageFile.native()); });
    rejects([&] { openFolder(nullptr, files.folder.native()); });
    expect(stub.launches == launches, "An invalid folder request cannot start a helper");
    stub.spawnError = ENOENT;
    rejects([&] { openFolder(window, files.folder.native()); }, "libglib2.0-bin");
    rejects([&] { chooseFile(window, false, image); }, "zenity");
    stub.spawnError = 0;
    stub.exitCode = 1;
    expect(chooseFile(window, false, image).empty() && chooseFolder(window, {}).empty(),
           "Cancel returns no file or folder");
    stub.exitCode = 2;
    rejects([&] { chooseFile(window, false, image); }, "Zenity");
    stub.exitCode = 0;
    auto save = [&] { return chooseFile(window, true, image); };
    for (const auto& bad :
         std::vector<std::string>{"relative.png\n", "/tmp/bad\nsecond\n", "/tmp/\xff\n",
                                  std::string(PATH_MAX, '/') + "\n", "", "/tmp/no-newline"}) {
        stub.output = bad;
        rejects(save);
    }
    const auto fresh = files.folder / "new";
    stub.output = fresh.native() + "\n";
    rejects([&] { chooseFile(window, false, image); }, "existing");
    expect(save() == fresh.native() + ".png" && stub.argument("--save") && !stub.prompts,
           "Add the default extension to a new save without prompting");
    stub.output = fresh.native() + ".PNG\n";
    expect(save() == fresh.native() + ".PNG", "Keep an explicit uppercase suffix");
    stub.output = files.folder.native() + "/\n";
    rejects(save, "filename");
    stub.output = files.imageFile.native() + "\n";
    rejects([&] { chooseFolder(window, {}); }, "folder");
    stub.output = files.link.native() + "\n";
    rejects(save, "regular file");
    auto stem = files.imageFile;
    stem.replace_extension();
    stub.output = stem.native() + "\n";
    expect(save().empty() && stub.prompts == 1 && stub.owner == window &&
               stub.question.find(files.imageFile.native()) != std::string::npos && stub.escape == "Cancel" &&
               stub.enter == "Cancel",
           "Closing the overwrite prompt declines the final suffixed destination");
    stub.button = int(Decision::Accept);
    expect(save() == files.imageFile.native(), "Only Replace accepts the existing destination");
    stub.promptError = true;
    rejects(save, "Fixture cannot display");
    stub.promptError = false;
    std::string saved;
    std::ifstream(files.imageFile) >> saved;
    expect(saved == "original" && !fs::exists(fresh.native() + ".png"),
           "File selection alone cannot create or replace the output");
}

void interaction(SDL_Window* window) {
    for (auto decision : {Decision::Cancel, Decision::Accept, Decision::Discard}) {
        stub.button = int(decision);
        expect(confirm(window, "Save changes?", "Save", true) == decision &&
                   stub.labels == std::vector<std::string>{"Cancel", "Save", "Discard"} &&
                   stub.enter == "Save" && stub.escape == "Cancel",
               "Save, discard and cancel are distinct");
    }
    expect(confirm(window, "Replace?", "Replace") == Decision::Cancel,
           "Unexpected button IDs cannot authorize a replacement");
    const auto id = SDL_GetWindowID(window);
    const auto before = SDL_GetTicks64();
    const auto now = milliseconds();
    expect(focused(window) == (SDL_GetKeyboardFocus() == window) &&
               minimized(window) == bool(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) &&
               before <= now && now <= SDL_GetTicks64(),
           "Window queries reflect the SDL host");

    SDL_FlushEvents(SDL_FIRSTEVENT, SDL_LASTEVENT);
    auto queue = [](SDL_Event event) {
        SDL_EventState(event.type, SDL_ENABLE);
        expect(SDL_PushEvent(&event) == 1, "Queue a synthetic input while the dialog owns focus");
    };
    SDL_Event input{};
    input.key.windowID = id;
    input.type = SDL_KEYDOWN;
    queue(input);
    input.key.windowID = id + 1;
    queue(input);
    input.key.windowID = id;
    input.type = SDL_KEYUP;
    queue(input);
    input = {};
    input.window.windowID = id;
    input.window.event = SDL_WINDOWEVENT_FOCUS_LOST;
    input.type = SDL_WINDOWEVENT;
    queue(input);
    input.window.event = SDL_WINDOWEVENT_CLOSE;
    queue(input);
    input = {};
    input.type = SDL_TEXTINPUT;
    input.text.windowID = id;
    queue(input);
    input = {};
    input.type = SDL_TEXTEDITING;
    input.edit.windowID = id;
    queue(input);
    input = {};
    input.type = SDL_TEXTEDITING_EXT;
    input.editExt.windowID = id;
    input.editExt.text = SDL_strdup("composition");
    queue(input);
    input = {};
    input.type = SDL_MOUSEBUTTONDOWN;
    input.button.windowID = id;
    queue(input);
    input.type = SDL_MOUSEBUTTONUP;
    queue(input);
    input = {};
    input.type = SDL_MOUSEWHEEL;
    input.wheel.windowID = id;
    queue(input);
    input = {};
    input.type = SDL_DROPFILE;
    input.drop.windowID = id;
    input.drop.file = SDL_strdup("/tmp/ignored");
    queue(input);
    input.type = SDL_DROPTEXT;
    input.drop.file = SDL_strdup("ignored");
    queue(input);
    stub.exitCode = 1;
    expect(chooseFile(window, false, image).empty(), "Use the actual chooser cancellation path");
    expect(!SDL_HasEvent(SDL_TEXTINPUT) && !SDL_HasEvent(SDL_TEXTEDITING) &&
               !SDL_HasEvent(SDL_TEXTEDITING_EXT),
           "Queued typing and composition cannot reach the window behind the chooser");
    expect(!SDL_HasEvent(SDL_MOUSEBUTTONDOWN) && !SDL_HasEvent(SDL_MOUSEWHEEL) &&
               !SDL_HasEvent(SDL_DROPFILE) && !SDL_HasEvent(SDL_DROPTEXT),
           "Queued clicks, scrolling and drops cannot reach the window behind the chooser");
    expect(SDL_HasEvent(SDL_KEYUP) && SDL_HasEvent(SDL_MOUSEBUTTONUP), "Retain release events");
    SDL_Event events[4]{};
    expect(SDL_PeepEvents(events, 4, SDL_GETEVENT, SDL_KEYDOWN, SDL_KEYDOWN) == 1 &&
               events[0].key.windowID == id + 1,
           "Keep keyboard input for other windows");
    expect(SDL_PeepEvents(events, 4, SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT) == 2 &&
               events[0].window.event == SDL_WINDOWEVENT_FOCUS_LOST &&
               events[1].window.event == SDL_WINDOWEVENT_CLOSE,
           "Retain focus loss and close in order");
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::string_view(argv[1]) == "--reply") {
        const auto n = std::strlen(argv[3]);
        return write(STDOUT_FILENO, argv[3], n) == ssize_t(n) ? std::atoi(argv[2]) : 127;
    }
    SDL_Window* window = nullptr;
    int result = 0;
    try {
        expect(SDL_setenv("SDL_VIDEODRIVER", "dummy", 1) == 0 && SDL_Init(SDL_INIT_VIDEO) == 0,
               "Start SDL dummy video");
        window = SDL_CreateWindow("Dialog test", 0, 0, 64, 64, SDL_WINDOW_HIDDEN);
        expect(window != nullptr, "Create the hidden test owner");
        files(window);
        interaction(window);
        std::cout << checks
                  << " Linux dialog checks passed with SDL dummy video and wrapped desktop calls.\n";
    } catch (const std::exception& e) {
        std::cerr << "Linux dialog check " << checks + 1 << " failed. " << e.what() << '\n';
        result = 1;
    }
    if (window)
        SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
