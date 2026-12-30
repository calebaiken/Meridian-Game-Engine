#include "engine/package.hpp"
#include "engine/package_publish.hpp"
#include "engine/dependencies.hpp"
#include "engine/files.hpp"
#include "engine/media.hpp"
#include "engine/radiance.hpp"
#include "engine/rig.hpp"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <compare>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace meridian {
namespace {
using std::runtime_error;
using std::string;
using std::to_string;

string text(const fs::path& path) {
    return utf8(path.native());
}
void require(bool valid, const char* reason) {
    if (!valid)
        throw runtime_error(reason);
}
[[noreturn]] void failed(const char* operation, const fs::path& path) {
    auto code = GetLastError();
    throw runtime_error(string(operation) + " [" + text(path) + "] (Windows error " + to_string(code) + ")");
}

struct ComScope {
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComScope() {
        require(SUCCEEDED(status) || status == RPC_E_CHANGED_MODE,
                "Cannot initialize image and audio services");
    }
    ~ComScope() {
        if (SUCCEEDED(status))
            CoUninitialize();
    }
};

struct Close {
    void operator()(HANDLE h) const noexcept { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Close>;
Handle openFile(const fs::path& path, DWORD access, DWORD sharing, DWORD mode, DWORD flags) noexcept {
    auto h = CreateFileW(path.c_str(), access, sharing, nullptr, mode, flags, nullptr);
    return Handle(h == INVALID_HANDLE_VALUE ? nullptr : h);
}

// Identity survives case changes, path aliases and hard links. A 128-bit file
// ID also covers ReFS. Older file systems can supply the legacy index instead.
struct Identity {
    uint64_t volume = 0;
    std::array<uint8_t, 16> id{};
    auto operator<=>(const Identity&) const = default;
};
struct Stamp {
    Identity identity;
    uint64_t size = 0, modified = 0;
    bool directory = false;
    bool operator==(const Stamp&) const = default;
};
bool inspect(HANDLE file, Stamp& stamp) noexcept {
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || GetFileType(file) != FILE_TYPE_DISK || !GetFileInformationByHandle(file, &info))
        return false;
    // Staged entries are opened without following links. Never adopt a
    // redirected directory or a symlink substituted for one of our files.
    if (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        FILE_ATTRIBUTE_TAG_INFO attributes{};
        if (!GetFileInformationByHandleEx(file, FileAttributeTagInfo, &attributes, sizeof attributes) ||
            IsReparseTagNameSurrogate(attributes.ReparseTag))
            return false;
    }
    FILE_ID_INFO ext{};
    if (GetFileInformationByHandleEx(file, FileIdInfo, &ext, sizeof ext) &&
        std::any_of(std::begin(ext.FileId.Identifier), std::end(ext.FileId.Identifier),
                    [](auto byte) { return byte != 0; })) {
        stamp.identity.volume = ext.VolumeSerialNumber;
        std::memcpy(stamp.identity.id.data(), ext.FileId.Identifier, sizeof ext.FileId.Identifier);
    } else {
        stamp.identity.volume = info.dwVolumeSerialNumber;
        const uint64_t index = (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
        if (!index)
            return false;
        std::memcpy(stamp.identity.id.data(), &index, sizeof index);
    }
    stamp.directory = (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    // Adding and removing children changes the directory's write time.
    if (!stamp.directory) {
        stamp.size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
        stamp.modified =
            (uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
    }
    return true;
}

struct Input {
    Handle file;
    Stamp stamp;
    explicit Input(const fs::path& path)
        : file(openFile(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN)) {
        if (!file)
            failed("Cannot open local file", path);
        require(inspect(file.get(), stamp) && !stamp.directory && stamp.size,
                "Expected a nonempty local file");
    }
};

void discard(HANDLE file) noexcept {
    FILE_DISPOSITION_INFO remove{TRUE};
    SetFileInformationByHandle(file, FileDispositionInfo, &remove, sizeof remove);
}
constexpr DWORD entryFlags = FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT;
// Use the same ordinary drive paths as the player and media decoders. The
// required cgltf notice is longer than all generated, numbered asset paths.
constexpr std::wstring_view longestSuffix = L"\\licenses\\cgltf-LICENSE.txt";
constexpr size_t maxFileUnits = MAX_PATH - 1; // Reserve the NUL.
constexpr size_t maxFolderUnits = maxFileUnits - longestSuffix.size();

void checkDestination(const fs::path& destination) {
    const auto units = destination.native().size();
    if (units > maxFolderUnits)
        throw runtime_error("The required licenses/cgltf-LICENSE.txt path needs " +
                            to_string(units + longestSuffix.size()) + " UTF-16 units. The player limit is " +
                            to_string(maxFileUnits) + ". Choose a shorter destination of at most " +
                            to_string(maxFolderUnits) + " UTF-16 units. This folder uses " +
                            to_string(units) + " [" + text(destination) + "]");
}

// A sibling can have as little as one free unit. Keep a recognizable name
// when possible and let exclusive directory creation arbitrate collisions.
std::wstring stageName(size_t room) {
    GUID guid{};
    wchar_t id[40]{};
    require(SUCCEEDED(CoCreateGuid(&guid)) && StringFromGUID2(guid, id, 40),
            "Cannot name the package staging folder");
    const std::wstring token(id + 1, 18); // First three GUID fields, without braces.
    constexpr std::wstring_view prefix = L".meridian-", suffix = L".part";
    constexpr auto extra = prefix.size() + suffix.size();
    if (room < extra + 8)
        return token.substr(0, room);
    return std::wstring(prefix) + token.substr(0, room - extra) + std::wstring(suffix);
}

// Every entry is created exclusively. Keep the three directories pinned while
// populating them. On failure, delete only the recorded, unchanged objects by
// handle. A changed file or a foreign child keeps its directory on disk.
class Stage {
    std::array<fs::path, 3> dirs_;
    std::array<Handle, 3> pins_;
    std::map<fs::path, Stamp> owned_;
    uint64_t bytes_ = 0;

    void remember(const fs::path& path, const Stamp& expected) {
        auto file = openFile(path, FILE_READ_ATTRIBUTES, FILE_SHARE_READ, OPEN_EXISTING, entryFlags);
        Stamp stamp;
        require(inspect(file.get(), stamp) && !stamp.directory && stamp.size &&
                    stamp.identity == expected.identity && stamp.size == expected.size,
                "Staged file changed during packaging");
        owned_.emplace(path, stamp);
        bytes_ += stamp.size;
    }
    static void unwind(const fs::path& path, const Stamp& expected) noexcept {
        auto h = openFile(path, DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ, OPEN_EXISTING, entryFlags);
        Stamp current;
        if (inspect(h.get(), current) && current == expected)
            discard(h.get());
    }
    Stamp pin(size_t i) {
        pins_[i] = openFile(dirs_[i], FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, entryFlags);
        Stamp stamp;
        if (!inspect(pins_[i].get(), stamp) || !stamp.directory)
            throw runtime_error("Cannot safely track staging directory [" + text(dirs_[i]) + "]");
        return stamp;
    }
    void verify() {
        // Renaming requires releasing our directory pins. On a retry, pin
        // the same parents again before examining or enumerating any child.
        for (size_t i = 0; i < dirs_.size(); ++i)
            if (!pins_[i] && pin(i) != owned_.at(dirs_[i]))
                throw runtime_error("Staging directory changed [" + text(dirs_[i]) + "]");
        for (auto& [path, original] : owned_) {
            auto h = openFile(path, GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, entryFlags);
            Stamp current;
            if (!inspect(h.get(), current) || current != original)
                throw runtime_error("Staged entry was modified [" + text(path) + "]");
        }
        for (auto& dir : dirs_)
            for (auto& entry : fs::directory_iterator(dir))
                if (!owned_.contains(entry.path()))
                    throw runtime_error("Unexpected staging entry [" + text(entry.path()) + "]");
    }

    void reserveRoot(const fs::path& destination) {
        const auto leaf = destination.filename();
        const auto room = maxFolderUnits - destination.native().size() + leaf.native().size();
        // In the smallest namespace, try every candidate exactly once.
        constexpr std::wstring_view letters = L"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        const auto start = GetCurrentThreadId() % letters.size();
        const auto attempts = room == 1 ? letters.size() : 64;
        for (size_t attempt = 0; attempt < attempts; ++attempt) {
            auto name =
                room == 1 ? std::wstring(1, letters[(start + attempt) % letters.size()]) : stageName(room);
            if (CompareStringOrdinal(name.c_str(), -1, leaf.c_str(), -1, TRUE) == CSTR_EQUAL)
                continue;
            dirs_[0] = destination.parent_path() / name;
            if (CreateDirectoryW(root().c_str(), nullptr))
                return;
            const auto code = GetLastError();
            if (code != ERROR_ALREADY_EXISTS && code != ERROR_FILE_EXISTS)
                failed("Cannot create staging directory", root());
        }
        throw runtime_error("Cannot reserve a staging folder beside [" + text(destination) +
                            "]. Choose a shorter parent path with room for a temporary folder.");
    }
    template <class Writer> void write(const fs::path& path, uint64_t expected, Writer writer) {
        auto file = openFile(path, GENERIC_WRITE | FILE_READ_ATTRIBUTES | DELETE, 0, CREATE_NEW,
                             FILE_ATTRIBUTE_NORMAL);
        if (!file)
            failed("Cannot create package file", path);
        Stamp stamp;
        try {
            writer(file.get());
            if (!FlushFileBuffers(file.get()))
                failed("Cannot flush package data", path);
            require(inspect(file.get(), stamp) && stamp.size == expected, "Incomplete package file");
        } catch (...) {
            discard(file.get());
            throw;
        }
        file.reset(); // Closing the writer commits the final modification time.
        remember(path, stamp);
    }
    void writeText(const fs::path& path, std::string_view bytes) {
        require(bytes.size() <= UINT32_MAX, "Package document exceeds the single-file write limit");
        write(path, bytes.size(), [&](HANDLE file) {
            DWORD written = 0;
            if (!WriteFile(file, bytes.data(), DWORD(bytes.size()), &written, nullptr) ||
                written != bytes.size())
                failed("Cannot write package document", path);
        });
    }

  public:
    void create(const fs::path& destination) {
        for (size_t i = 0; i < dirs_.size(); ++i) {
            if (i == 0)
                reserveRoot(destination);
            else
                dirs_[i] = root() / (i == 1 ? L"assets" : L"licenses");
            const auto& path = dirs_[i];
            if (i && !CreateDirectoryW(path.c_str(), nullptr))
                failed("Cannot create staging directory", path);
            owned_.emplace(path, pin(i));
        }
    }
    ~Stage() {
        for (auto& [path, stamp] : owned_)
            if (!stamp.directory)
                unwind(path, stamp);
        for (size_t i = dirs_.size(); i-- > 0;) {
            pins_[i].reset();
            if (auto it = owned_.find(dirs_[i]); it != owned_.end())
                unwind(it->first, it->second);
        }
    }
    const fs::path& root() const noexcept { return dirs_[0]; }
    void copy(const Input& source, const fs::path& path) {
        write(path, source.stamp.size, [&](HANDLE file) {
            std::array<uint8_t, 65536> block;
            uint64_t left = source.stamp.size;
            while (left) {
                DWORD read = 0, written = 0;
                auto n = DWORD(std::min<uint64_t>(block.size(), left));
                if (!ReadFile(source.file.get(), block.data(), n, &read, nullptr) || !read)
                    failed("Cannot read source data", path);
                if (!WriteFile(file, block.data(), read, &written, nullptr) || written != read)
                    failed("Cannot write package data", path);
                left -= read;
            }
        });
    }
    void manifest(Scene&& scene, std::string_view mode) {
        // The directory rename publishes the whole project. A temporary
        // filename per document would exceed the player's path budget.
        writeText(root() / L"main.meridian", sceneDocument(std::move(scene)));
        writeText(root() / L"playback.txt", mode);
    }
    uint64_t finish(const fs::path& destination) {
        detail::publishPackage(root(), destination, [&] {
            verify();
            pins_ = {};
        });
        owned_.clear();
        return bytes_;
    }
};

enum class Kind { Image, Model, Sky, Audio };
Kind kind(AssetRole role) {
    switch (role) {
    case AssetRole::Model:
        return Kind::Model;
    case AssetRole::Sky:
        return Kind::Sky;
    case AssetRole::Audio:
        return Kind::Audio;
    case AssetRole::EntityPath:
        throw runtime_error("Remove the path or change the shape to a sprite or model");
    default:
        return Kind::Image;
    }
}
string ownerName(const Scene& scene, AssetOwner owner) {
    auto i = owner.index;
    switch (owner.role) {
    case AssetRole::Sky:
        return "Environment sky";
    case AssetRole::Audio:
        return "Audio " + to_string(i + 1);
    case AssetRole::Model:
        return "Model " + scene.entities[i].name;
    case AssetRole::Sprite:
        return "Sprite " + scene.entities[i].name;
    case AssetRole::EntityPath:
        return "Entity " + scene.entities[i].name;
    default:
        constexpr const char* maps[] = {"albedo", "normal", "ORM", "emissive"};
        return "Material " + scene.materials[i].name + " " + maps[int(owner.role) - int(AssetRole::Albedo)];
    }
}
[[noreturn]] void assetError(const string& owner, const string& path, const string& reason) {
    auto message = owner + " [" + (path.empty() ? "missing path" : path) + "] " + reason;
    // Preserve the diagnostic after an invalid embedded NUL in a path.
    std::replace(message.begin(), message.end(), '\0', '?');
    throw runtime_error(message);
}
fs::path argument(const string& raw, const char* role) {
    try {
        return localFile(raw);
    } catch (const std::exception& err) {
        assetError(role, raw, err.what());
    }
}

// Generated names retain only known Studio file types. In particular a
// decoder accepting the contents of a renamed executable is insufficient.
string extension(const fs::path& path, Kind type) {
    auto ext = text(path.extension());
    for (auto& c : ext)
        if (c >= 'A' && c <= 'Z')
            c = char(c + ('a' - 'A'));
    switch (type) {
    case Kind::Image:
        require(ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp",
                "Use a PNG, JPEG or BMP image");
        break;
    case Kind::Model:
        require(ext == ".glb", "Use a self-contained GLB model");
        break;
    case Kind::Sky:
        require(ext == ".hdr", "Use a Radiance HDR panorama");
        break;
    case Kind::Audio:
        require(ext == ".wav" || ext == ".mp3" || ext == ".flac" || ext == ".m4a",
                "Use WAV, MP3, FLAC or M4A audio");
        break;
    }
    return ext;
}

void validateSource(const Scene& scene) {
    for (auto& e : scene.entities)
        if ((e.shape == Shape::Model || e.shape == Shape::Sprite) && e.path.empty())
            assetError((e.shape == Shape::Model ? "Model " : "Sprite ") + e.name, e.path,
                       "Choose a source file");
    visitAssetPaths(scene, [&](const string& path, AssetOwner owner) {
        try {
            const auto type = kind(owner.role);
            require(!path.empty(), "Choose a source file");
            require(path.find('\0') == string::npos, "Asset path contains an embedded NUL");
            require(fs::path(wide(path)).is_absolute(), "Resolve the scene's asset paths before packaging");
            extension(localFile(path), type);
        } catch (const std::exception& err) {
            assetError(ownerName(scene, owner), path, err.what());
        }
    });
    validate(scene);
}

struct Asset {
    string bundled;
    Kind type;
    int width = 0, height = 0;
    size_t clips = 0;
};

class Assets {
    Stage& stage_;
    ProjectReport& report_;
    std::optional<Media> media_;
    std::map<Identity, Asset> files_;
    std::map<string, const Asset*> paths_;

    void decode(Asset& asset, const string& staged) {
        switch (asset.type) {
        case Kind::Image: {
            auto image = loadImage(staged);
            asset.width = image.width;
            asset.height = image.height;
            break;
        }
        case Kind::Model: {
            auto model = loadModel(staged);
            asset.clips = animationClips(model).size();
            break;
        }
        case Kind::Sky:
            loadRadiance(staged);
            break;
        case Kind::Audio:
            if (!media_)
                media_.emplace();
            media_->verifyAudio(staged);
            break;
        }
    }
    const Asset& get(const string& name, Kind type) {
        if (auto i = paths_.find(name); i != paths_.end()) {
            require(i->second->type == type, "File has incompatible uses");
            return *i->second;
        }
        auto path = localFile(name);
        Input source(path);
        auto i = files_.find(source.stamp.identity);
        if (i == files_.end()) {
            if (type != Kind::Audio)
                require(source.stamp.size <= (256u << 20), "Visual asset exceeds the 256 MiB input limit");
            auto leaf = "a" + to_string(report_.assets + 1) + extension(path, type);
            auto file = stage_.root() / L"assets" / leaf;
            stage_.copy(source, file);
            Asset asset{"assets/" + leaf, type};
            decode(asset, text(file));
            i = files_.emplace(source.stamp.identity, std::move(asset)).first;
            ++report_.assets;
            report_.assetBytes += source.stamp.size;
        }
        require(i->second.type == type, "One file is linked under incompatible asset types");
        paths_.emplace(name, &i->second);
        return i->second;
    }
    void checkGrids(const Scene& original) const {
        if (original.spriteClips.empty())
            return;
        std::map<uint32_t, const SpriteClip*> clips;
        std::map<uint32_t, const SurfaceMaterial*> materials;
        for (auto& clip : original.spriteClips)
            clips.emplace(clip.id, &clip);
        for (auto& mat : original.materials)
            materials.emplace(mat.id, &mat);
        for (auto& e : original.entities) {
            if (!e.spriteClip)
                continue;
            const auto& clip = *clips.at(e.spriteClip);
            const auto* material = e.material ? materials.at(e.material) : nullptr;
            auto check = [&](const string& path) {
                if (path.empty())
                    return;
                auto& image = *paths_.at(path);
                if (image.width % clip.columns || image.height % clip.rows)
                    assetError("Sprite " + e.name + (material ? " material " + material->name : ""), path,
                               "Image dimensions must be divisible by the grid of clip " + clip.name);
            };
            // Overrides replace the whole surface. The fallback sprite image
            // still ships and must decode, but only displayed maps use the grid.
            if (material) {
                check(material->albedo);
                check(material->normal);
                check(material->orm);
                check(material->emissive);
            } else {
                check(e.path);
            }
        }
    }

  public:
    Assets(Stage& stage, ProjectReport& report) : stage_(stage), report_(report) {}
    void collect(const Scene& source, Scene& bundled) {
        visitAssetPaths(bundled, [&](string& path, AssetOwner owner) {
            try {
                auto& asset = get(path, kind(owner.role));
                if (owner.role == AssetRole::Model) {
                    const int clip = source.entities[owner.index].animation.clip;
                    require(clip < 0 || size_t(clip) < asset.clips, "Animation clip missing in linked GLB");
                }
                path = asset.bundled;
                ++report_.references;
            } catch (const std::exception& err) {
                assetError(ownerName(source, owner), path, err.what());
            }
        });
        checkGrids(source);
    }
};

void runtimeFile(Stage& stage, const fs::path& source, const fs::path& relative) {
    try {
        stage.copy(Input(source), stage.root() / relative);
    } catch (const std::exception& err) {
        assetError("Player file", text(source), err.what());
    }
}
} // namespace

ProjectReport packageProject(const Scene& source, const string& player, const string& output,
                             PlaybackMode mode) {
    require(mode == PlaybackMode::Simulation || mode == PlaybackMode::Sequence, "Invalid player mode");
    auto destination = argument(output, "Package destination");
    if (destination.filename().empty())
        destination = destination.parent_path();
    checkDestination(destination);
    const auto parent = destination.parent_path();
    std::error_code ec;
    if (!fs::is_directory(parent, ec))
        assetError("Package destination", output, "Choose an existing parent folder for the package");
    if (GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES)
        throw runtime_error("Package destination already exists [" + output + "]");
    if (GetLastError() != ERROR_FILE_NOT_FOUND)
        failed("Cannot check package destination", destination);
    validateSource(source);
    const auto executable = argument(player, "Player file");
    ComScope services;
    ProjectReport report;
    Stage stage;
    stage.create(destination);
    runtimeFile(stage, executable, L"MeridianPlayer.exe");
    for (auto* name : {L"cgltf-LICENSE.txt", L"json-LICENSE.txt"}) {
        auto notice = fs::path(L"licenses") / name;
        runtimeFile(stage, executable.parent_path() / notice, notice);
    }
    Scene bundled = source;
    Assets(stage, report).collect(source, bundled);
    stage.manifest(std::move(bundled), mode == PlaybackMode::Simulation ? "simulation\n" : "sequence\n");
    report.bytes = stage.finish(destination);
    return report;
}
} // namespace meridian
