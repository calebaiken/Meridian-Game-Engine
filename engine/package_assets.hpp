#pragma once
#include "engine/package.hpp"
#include "engine/dependencies.hpp"
#include "engine/files.hpp"
#include "engine/media.hpp"
#include "engine/radiance.hpp"
#include "engine/rig.hpp"
#include <algorithm>
#include <map>
#include <optional>
#include <stdexcept>
#include <utility>

namespace meridian::package_assets {
using std::runtime_error;
using std::string;
using std::to_string;

inline void require(bool valid, const char* reason) {
    if (!valid)
        throw runtime_error(reason);
}

enum class Kind { Image, Model, Sky, Audio };
inline Kind kind(AssetRole role) {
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
inline string ownerName(const Scene& scene, AssetOwner owner) {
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
[[noreturn]] inline void assetError(const string& owner, const string& path, const string& reason) {
    auto message = owner + " [" + (path.empty() ? "missing path" : path) + "] " + reason;
    // Preserve the diagnostic after an invalid embedded NUL in a path.
    std::replace(message.begin(), message.end(), '\0', '?');
    throw runtime_error(message);
}
inline fs::path argument(const string& raw, const char* role) {
    try {
        return localFile(raw);
    } catch (const std::exception& err) {
        assetError(role, raw, err.what());
    }
}

// Generated names retain only known Studio file types. In particular a
// decoder accepting the contents of a renamed executable is insufficient.
inline string extension(const fs::path& path, Kind type) {
    auto ext = utf8(path.extension().native());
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

inline void validateSource(const Scene& scene) {
    for (auto& e : scene.entities)
        if ((e.shape == Shape::Model || e.shape == Shape::Sprite) && e.path.empty())
            assetError((e.shape == Shape::Model ? "Model " : "Sprite ") + e.name, e.path,
                       "Choose a source file");
    visitAssetPaths(scene, [&](const string& path, AssetOwner owner) {
        try {
            const auto type = kind(owner.role);
            require(!path.empty(), "Choose a source file");
            require(path.find('\0') == string::npos, "Asset path contains an embedded NUL");
            require(nativePath(path).is_absolute(), "Resolve the scene's asset paths before packaging");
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

// The host supplies its native file identity, checked copy and staging directory.
template <class Input, class Stage> class Assets {
    using Identity = decltype(std::declval<Input>().stamp.identity);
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
            auto file = stage_.root() / "assets" / leaf;
            stage_.copy(source, file);
            Asset asset{"assets/" + leaf, type};
            decode(asset, utf8(file.native()));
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
                    const auto& animation = source.entities[owner.index].animation;
                    require(animation.clip < 0 || size_t(animation.clip) < asset.clips,
                            "Animation clip missing in linked GLB");
                    require(animation.nextClip < 0 || size_t(animation.nextClip) < asset.clips,
                            "Next animation clip missing in linked GLB");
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
} // namespace meridian::package_assets
