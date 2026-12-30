# Portable player projects

A project folder contains a copy of the [native player](player.md), a scene and the files that scene references. Move the folder as a unit. Keep the original scene and its source assets for further editing.

Choose a **new folder name** under an existing local directory. The packager refuses an existing file or folder, including an empty folder. To publish another revision, choose a different name. Use the matching player distributed with your installed version of Meridian.

On Windows, keep the full project folder path within **232 UTF-16 units**, including the drive and separators. Apply the same limit if you move the project. The longest required suffix, `\licenses\cgltf-LICENSE.txt`, uses 27 more units. This keeps every file within 259 units plus the terminating NUL, so ordinary player and decoder paths work without enabling extended paths. A character outside the basic multilingual plane occupies two units. The packager checks the normalized absolute destination before copying files and reports the measured length and supported maximum. If it exceeds the limit, choose a shorter folder name or move the project closer to the drive root.

```text
Project/
    MeridianPlayer.exe
    main.meridian
    playback.txt
    licenses/
        cgltf-LICENSE.txt
        json-LICENSE.txt
    assets/
        a1.png
        a2.glb
        ...
```

The asset filenames above illustrate a possible package. Each receives a short number in first-reference order and a lowercase file extension. An empty project still has an `assets` folder. The marker `playback.txt` contains either `simulation` or `sequence` followed by a single LF byte. The marker selects the playback mode at startup.

## Included dependencies

| Source | Package behavior |
| --- | --- |
| Environment | Include a linked Radiance `.hdr` even if the background is hidden. |
| Models | Include self-contained `.glb` files. Check the selected animation clip on every instance. |
| Sprites | Include the fallback image even when the sprite uses a material override. |
| Materials | Include albedo, normal, ORM and emissive files, including maps on unused materials. |
| Audio | Include each linked WAV, MP3, FLAC or M4A source, including muted clips. |

Sprite and material images use PNG, JPEG or BMP. Disabled and locked entities retain their files. A primitive with a stale file path must have that path cleared before packaging. The packager never scans source folders for additional content. It copies only the selected player, its two required license files and the scene's dependencies.

An exact repeated path reuses its existing record. Different spellings of the same Windows file, including hard links, reuse one copy when their volume and file identifiers match. Independent files stay separate, even when their contents or names are identical. The first matching path supplies the extension. Windows paths must resolve to existing local files.

The scene's asset fields contain relative paths such as `assets/a1.png`. The original files remain unchanged. Scene labels, audio metadata and data embedded in imported files are preserved. Review those separately before distributing a project.

## C++ integration

```cpp
#include "engine/package.hpp"

using namespace meridian;
Scene source = loadScene(scenePath);
ProjectReport report = packageProject(source, installedPlayer, newFolder,
                                      PlaybackMode::Sequence);
```

`loadScene` resolves asset paths against the source document. When starting with an in-memory scene, supply absolute local paths or call `resolveAssets(scene, scenePath)` first. The API accepts UTF-8 paths. The host supplies a trusted player executable with an adjacent `licenses` directory. Packaging checks that the executable and notices are nonempty local files. It does not run or authenticate the supplied binary.

The return value counts the finished project. `bytes` includes the player, licenses, playback marker, scene and all asset files. `assetBytes` counts only the bundled asset payloads. `assets` counts unique asset files and `references` counts every referenced asset field. Byte counts describe file contents. Filesystem allocation and directory overhead vary by volume.

`visitAssetPaths(scene, callback)` in `engine/dependencies.hpp` accepts a const or editable scene. Its callback receives either the path alone or the path and an `AssetOwner`. The owner records the role and the zero-based index in the relevant scene array. The sky uses index zero. Traversal runs in order through the sky, entities, audio clips and each material's four maps.

## Validation and publication

The packager copies in 64 KiB blocks. It validates the staged bytes of each unique dependency once with the corresponding engine loader. It retains image dimensions and animation counts for further checks. The visual input limit is 256 MiB per file. The existing [GLB](rigging.md), [RGBE](radiance.md) and image decoding limits also apply.

For a [sprite sheet](sprites.md), each displayed image must divide evenly into the chosen grid. With a material override, the grid applies to the override's maps. The original sprite image still has to decode. This allows a fallback image with a different layout.

Only projects with audio start Media Foundation for this check. `Media::verifyAudio(path)` decodes each distinct audio source to the same 48 kHz stereo PCM16 format used by [playback](native-media.md). It discards each block without opening a sound device. It checks the declared extent of the RIFF container and each of its top-level chunks, up to 65,536 chunks. It rejects empty streams, reported decoder errors, format changes and misaligned blocks.

The limits are 48 hours of decoded audio, 32 MiB per PCM block, 33,554,432 packets and at most 256 consecutive nonterminal empty packets. Intentional silence and a clip extending past the end of its source remain valid. The check cannot detect corruption that a codec silently conceals or guarantee that a different computer has the same codecs.

The package is assembled in a fresh sibling directory. Its temporary name fits the same path budget as the finished folder. A very deep parent needs a free sibling name as well as the destination. With only one unit available, the packager checks all alphanumeric names, excluding the requested destination. It writes the compact scene and playback marker directly to exclusive files in that directory. Each is flushed and checked before the directory rename publishes the complete project.

The final rename never requests overwrite. The packager checks its recorded entries and refuses unexpected children before publication. On failure it attempts to remove only entries it created, using their Windows identities. File length and last-write time must also match. An edited, newly added or locked file can leave a staging directory for inspection. A forced process exit can do the same. The checks are intended to avoid accidental data loss. They cannot prevent an outside process from racing the final rename or restoring a file's exact metadata.

When Windows denies access or reports a sharing or lock violation during the rename, Meridian first confirms that the destination is still absent. It can then retry after delays of 10, 20, 40, 80 and 160 milliseconds, checking the staged directory and files again before each attempt. The first successful rename publishes immediately. A lasting lock, changed staging contents or a competing publisher stops the export.

An asset failure reports the owner, original path and reason. Verify that every dependency is available locally, that the selected model clips still exist and that active sheet layouts match. The destination volume needs enough available space for one copy of the project.

## Reproduction

Run `build\out\Release\test-package.exe` on Windows after building the test target. Use a local temporary directory that supports hard links. The test's generated scratch root must fit within 179 UTF-16 units to leave room for the 181-unit fixture. The fixture uses generated images, numerical GLB data, an HDR sample, silent audio and inert stand-ins for the player and notices. It checks moving the folder, reference resolution, byte totals, duplicate references, missing and malformed inputs, and two publishers competing for the same destination.

The path regression creates a 181-unit parent with a Unicode project name, reads a notice at exactly 259 units and expects a 260-unit notice to fail before the player is opened. It also creates a 230-unit parent with 34 occupied sibling names, forces a late sprite grid failure and retries with the same one-character destination. The two successful exports must have identical relative scene documents.

The optional `--interference` run introduces an edited file and a foreign note into separate temporary staging folders. It requires the edited or added file to survive failure while unmodified output is removed. The fixture reports a missed timing window as a failure. Launching a real installed player and checking its rendered output requires the separate player integration tests.

The Windows 0.4 development run on 2026-12-30 passed 351 checks in the standard suite and 368 in the separate run with interference enabled. The [independent package review](qa-package.md) passed 526 assertions, including 43 rejected exports that left the scratch inventory intact. After relocation, three pairs of software-rendered frames matched across 46,080 pixels, with 12 matching object picks and 24,000 matching PCM samples.
