#include "editor/controls.hpp"
#include "engine/installation.hpp"
#ifdef _WIN32
#include <shlobj.h>
#include <shellapi.h>
#endif
#include <chrono>
#include <system_error>
#include <utility>

namespace meridian {
using namespace controls;
namespace {
bool invalidCharacter(unsigned char c) {
    return c < 32 || std::strchr("<>:\"/\\|?*", c);
}
} // namespace

// Exactly one child of the chosen parent. Check the stem too, since Windows
// treats names such as AUX.txt and COM1 .data as device names.
const char* Studio::projectNameIssue(const std::string& name) {
    if (name.empty())
        return "Enter a name for the new folder.";
    if (name.back() == '.' || name.back() == ' ')
        return "Choose a folder name without a trailing space or period.";
    if (std::any_of(name.begin(), name.end(), invalidCharacter))
        return "Use one folder name without slashes or any of < > : \" | ? *";
    auto stem = name.substr(0, name.find('.'));
    while (!stem.empty() && stem.back() == ' ')
        stem.pop_back();
    for (auto& c : stem)
        if (c >= 'a' && c <= 'z')
            c -= 'a' - 'A';
    bool port = stem.starts_with("LPT") || stem.starts_with("COM");
    if (stem == "CON" || stem == "PRN" || stem == "NUL" || stem == "AUX" || stem == "CONIN$" ||
        stem == "CONOUT$" ||
        (port && ((stem.size() == 4 && stem[3] >= '1' && stem[3] <= '9') || stem.substr(3) == "¹" ||
                  stem.substr(3) == "²" || stem.substr(3) == "³")))
        return "Windows reserves this name. Choose a different folder name.";
    try {
        if (nativePath(name).native().size() > 255) {
#ifdef _WIN32
            return "Shorten the folder name to 255 characters or fewer.";
#else
            return "Shorten the folder name to 255 UTF-8 bytes or fewer.";
#endif
        }
    } catch (const std::exception&) {
        return "Enter a valid Unicode folder name.";
    }
    return nullptr;
}

namespace {
bool nameInput(std::string& name) {
    // Preserve pasted Unicode, including overlong names so the user can fix them.
    auto resize = [](ImGuiInputTextCallbackData* data) {
        auto& text = *static_cast<std::string*>(data->UserData);
        text.resize(data->BufTextLen);
        data->Buf = text.data();
        return 0;
    };
    FieldBorder border;
    return I::InputText("##projectName", name.data(), name.capacity() + 1,
                        ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AutoSelectAll, resize,
                        &name);
}

} // namespace

#ifdef _WIN32
std::string desktop::chooseFolder(NativeWindow owner, const std::string& parent) {
    auto check = [](HRESULT hr) {
        if (FAILED(hr))
            throw std::runtime_error("Cannot select this folder. Try another local folder.");
    };
    Microsoft::WRL::ComPtr<IFileOpenDialog> picker;
    check(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker)));
    FILEOPENDIALOGOPTIONS flags{};
    check(picker->GetOptions(&flags));
    check(picker->SetOptions(flags | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
                             FOS_NOCHANGEDIR | FOS_DONTADDTORECENT));
    picker->SetTitle(L"Choose where to create the project folder");
    picker->SetOkButtonLabel(L"Choose folder");
    Microsoft::WRL::ComPtr<IShellItem> item;
    if (!parent.empty() &&
        SUCCEEDED(SHCreateItemFromParsingName(wide(parent).c_str(), nullptr, IID_PPV_ARGS(&item))))
        picker->SetFolder(item.Get());
    HRESULT result = picker->Show(owner);
    if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED))
        return {};
    check(result);
    check(picker->GetResult(item.ReleaseAndGetAddressOf()));
    PWSTR raw{};
    check(item->GetDisplayName(SIGDN_FILESYSPATH, &raw));
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> held(raw, &CoTaskMemFree);
    return utf8(localFile(utf8(raw)).native());
}

void desktop::openFolder(NativeWindow owner, const std::string& path) {
    const auto folder = localFile(path);
    const auto attributes = GetFileAttributesW(folder.c_str());
    if (!owner || attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
        INT_PTR(ShellExecuteW(owner, L"explore", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
        throw std::runtime_error("Cannot open the folder. Check its location.");
}
#endif

namespace {
void pathTip(const std::string& path) {
    I::BeginTooltip();
    I::PushTextWrapPos(440);
    I::TextUnformatted(path.c_str());
    I::PopTextWrapPos();
    I::EndTooltip();
}

// Prefer whole folders. For a single overlong leaf never split a UTF-8 glyph.
void pathLine(const std::string& path, float space, int tint) {
    std::string label = path;
    if (I::CalcTextSize(path.c_str()).x > space) {
        std::string prefix = path.size() >= 3 && path[1] == ':' ? path.substr(0, 3) + "…" : "…";
        space -= I::CalcTextSize(prefix.c_str()).x;
        size_t lo = 0, hi = path.size();
        while (lo < hi) {
            auto mid = (lo + hi) / 2;
            while (mid > lo && (path[mid] & 0xc0) == 0x80)
                --mid;
            if (I::CalcTextSize(path.c_str() + mid).x <= space)
                hi = mid;
            else {
                lo = mid + 1;
                while (lo < hi && (path[lo] & 0xc0) == 0x80)
                    ++lo;
            }
        }
        const auto slash = path.find_first_of("\\/", hi);
        if (slash != path.npos && slash + 1 < path.size())
            hi = slash;
        label = prefix + path.substr(hi);
    }
    txt(tint, label.c_str());
    if (I::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayNormal))
        pathTip(path);
}

std::string storage(uint64_t bytes) {
    if (bytes < 1024)
        return std::to_string(bytes) + " B";
    constexpr const char* suffix[] = {"KiB", "MiB", "GiB", "TiB"};
    double amount = double(bytes) / 1024;
    int unit = 0;
    while (amount >= 1024 && unit < 3) {
        amount /= 1024;
        ++unit;
    }
    char text[40];
    std::snprintf(text, sizeof(text), "%.2f %s", amount, suffix[unit]);
    return text;
}

struct ParentError : std::runtime_error {
    ParentError() : std::runtime_error("Choose an existing local folder to save in.") {}
};
struct NameError : std::runtime_error {
    NameError() : std::runtime_error("That folder already exists. Choose another name.") {}
};
} // namespace

bool Studio::startProject() {
    if (!project.active || packaging() || project.report || simulating || playing || writer)
        return false;
    project.error.clear();
    if (auto* issue = projectNameIssue(project.name)) {
        project.error = issue;
        project.focus = ProjectDialog::Name;
        return false;
    }
    try {
        project.focus = ProjectDialog::Browse;
        if (project.parent.empty() || !nativePath(project.parent).is_absolute())
            throw ParentError();
        auto output = localFile(project.parent) / nativePath(project.name);
        project.destination = utf8(output.native());
        project.focus = ProjectDialog::None;
        // Freeze the authored document, not the current simulation or scrubbed pose.
        // The worker only owns values. It never calls ImGui, the renderer or Studio.
        project.job = std::async(
            std::launch::async, [authored = scene, source = path, output, mode = project.mode]() mutable {
                std::error_code ec;
                if (!fs::is_directory(output.parent_path(), ec))
                    throw ParentError();
                auto existing = fs::symlink_status(output, ec);
                if (ec && ec != std::errc::no_such_file_or_directory)
                    throw ParentError();
                if (fs::exists(existing))
                    throw NameError();
                // The packager repeats these preflights and publishes without replacement.
                if (!source.empty())
                    resolveAssets(authored, source);
                return packageProject(authored, installedPlayerPath(), utf8(output.native()), mode);
            });
        return true;
    } catch (const std::exception& e) {
        project.error = e.what();
        return false;
    }
}

void Studio::pollProject() {
    if (!packaging() || project.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
    try {
        project.report = project.job.get();
        project.focus = ProjectDialog::Done;
    } catch (const NameError& e) {
        project.focus = ProjectDialog::Name;
        project.error = e.what();
    } catch (const ParentError& e) {
        project.focus = ProjectDialog::Browse;
        project.error = e.what();
    } catch (const std::exception& e) {
        project.error = e.what();
    } catch (...) {
        project.error = "Could not create the project. Check the linked files and destination.";
    }
}

void Studio::projectDialog() {
    constexpr auto title = "Portable project";
    if (!I::IsPopupOpen(title)) {
        if (!packaging()) {
            project.active = false;
            return;
        }
        I::OpenPopup(title);
    }
    if (!project.active) {
        project = {};
        project.active = true;
        project.focus = ProjectDialog::Name;
        project.name = scene.name + " Player";
        std::replace_if(project.name.begin(), project.name.end(), invalidCharacter, '_');
        if (!path.empty())
            project.parent = utf8(localFile(path).parent_path().native());
    }
    // Escape pressed during the copy cannot dismiss a result the user has not seen yet.
    const bool wasWorking = packaging();
    pollProject();
    const auto display = I::GetIO().DisplaySize;
    I::SetNextWindowPos({display.x * .5f, display.y * .5f}, ImGuiCond_Always, {.5f, .5f});
    I::SetNextWindowSize({480, 400});
    if (!I::BeginPopupModal(title, nullptr,
                            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
                                ImGuiWindowFlags_NoScrollbar))
        return;
    const bool working = packaging();
    const auto focus = std::exchange(project.focus, ProjectDialog::None);
    const bool escape = !wasWorking && !I::IsAnyItemActive() && I::IsKeyPressed(ImGuiKey_Escape, false);
    const bool sequence = project.mode == PlaybackMode::Sequence;
    auto close = [&] {
        project.active = false;
        I::CloseCurrentPopup();
    };
    auto message = [&](const char* text, int tint) {
        I::SetCursorPosY(295);
        I::BeginChild("Project message", {0, 55});
        I::PushTextWrapPos(0);
        txt(tint, text);
        I::PopTextWrapPos();
        I::EndChild();
    };
    if (project.report) {
        const auto& report = *project.report;
        I::PushFont(bold, 20);
        txt(success, "Portable project created");
        I::PopFont();
#ifdef _WIN32
        note("Share the whole folder. Open MeridianPlayer.exe to play it.");
#else
        note("Share the whole folder. Run MeridianPlayer on Linux.");
#endif
        I::SetCursorPosY(107);
        txt(gold, "Destination");
        pathLine(project.destination, width(), cream);
        pad();
        I::Separator();
        label("Player mode");
        I::TextUnformatted(sequence ? "Sequence" : "Simulation");
        label("Linked files");
        I::Text("%zu asset%s from %zu reference%s", report.assets, report.assets == 1 ? "" : "s",
                report.references, report.references == 1 ? "" : "s");
        label("Asset size");
        I::TextUnformatted(storage(report.assetBytes).c_str());
        label("Total size");
        txt(cream, storage(report.bytes).c_str());
        if (!project.error.empty()) {
            I::SetCursorPosY(325);
            txt(rose, project.error.c_str());
        }
        I::SetCursorPosY(358);
        if (button("Copy path", 119, 3))
            I::SetClipboardText(project.destination.c_str());
        if (I::IsItemFocused() && I::GetIO().NavVisible)
            pathTip(project.destination);
        I::SameLine();
        if (button("Open folder", 138, 3)) {
            // Open only the published directory. Never invoke the player on export.
            try {
                desktop::openFolder(window, project.destination);
                project.error.clear();
            } catch (const std::exception& e) {
                project.error = e.what();
            }
        }
        I::SameLine();
        if (focus == ProjectDialog::Done)
            I::SetKeyboardFocusHere();
        if (button("Done", -1, 2) || escape)
            close();
        I::EndPopup();
        return;
    }

    note("Copies your scene, linked files and the player.\nIncludes unsaved edits. The source stays "
         "unchanged.");
    I::BeginDisabled(working);
    I::SetCursorPosY(86);
    label("Folder name", .25f);
    if (focus == ProjectDialog::Name)
        I::SetKeyboardFocusHere();
    if (nameInput(project.name))
        project.error.clear();
    I::SetCursorPosY(123);
    label("Save in", .25f);
    const float folderSpace = width() - 104;
    I::AlignTextToFramePadding();
    if (project.parent.empty())
        txt(muted, "Choose a folder");
    else
        pathLine(project.parent, folderSpace, cream);
    I::SameLine(370);
    if (focus == ProjectDialog::Browse)
        I::SetKeyboardFocusHere();
    if (button("Browse…", -1, 3) && window) {
        project.focus = ProjectDialog::Browse;
        try {
            auto folder = desktop::chooseFolder(window, project.parent);
            if (!folder.empty()) {
                project.parent = std::move(folder);
                project.error.clear();
            }
        } catch (const std::exception& e) {
            project.error = e.what();
        }
    }
    if (I::IsItemFocused() && !project.parent.empty() && I::GetIO().NavVisible)
        pathTip(project.parent);
    const auto* issue = projectNameIssue(project.name);
    I::SetCursorPosY(161);
    if (project.parent.empty())
        txt(muted, "Choose an existing folder on a local drive.");
    else if (!issue) {
        std::string dest = project.parent;
        if (dest.back() != '\\' && dest.back() != '/')
            dest += char(fs::path::preferred_separator);
        pathLine(dest + project.name, width(), muted);
    }
    I::SetCursorPosY(187);
    I::Separator();
    txt(gold, "Player mode");
    I::SetCursorPosY(218);
    {
        FieldBorder border;
        if (I::RadioButton("Simulation", !sequence))
            project.mode = PlaybackMode::Simulation;
        I::SameLine(238);
        if (I::RadioButton("Sequence", sequence))
            project.mode = PlaybackMode::Sequence;
    }
    I::EndDisabled();
    I::SetCursorPosY(255);
    if (project.mode == PlaybackMode::Simulation)
        note("Runs physics and fields with scene audio.\nCamera keys and object tracks stay off.");
    else {
        char detail[160];
        std::snprintf(detail, sizeof(detail),
                      "Plays camera keys, object tracks and audio.\nDuration %.2f s. Physics stays off.",
                      scene.duration);
        note(detail);
    }
    if (working) {
        message("Creating the project folder. Meridian will stay open until copying finishes.", cream);
        I::SetCursorPosY(368);
        I::ProgressBar(-float(I::GetTime()), {-1, 10}, "");
    } else {
        if (issue)
            message(issue, rose);
        else if (!project.error.empty())
            message(project.error.c_str(), rose);
        else if (workspace == 2)
            message("Only recorded poses are included. Use K in Cinematic to store a pose before exporting.",
                    muted);
        I::SetCursorPosY(358);
        if (button("Cancel", 96, 3) || escape)
            close();
        I::SameLine();
        I::BeginDisabled(issue || project.parent.empty());
        if (button("Create folder", -1, 2) && !escape)
            startProject();
        I::EndDisabled();
    }
    I::EndPopup();
}
} // namespace meridian
