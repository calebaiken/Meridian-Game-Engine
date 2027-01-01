# Linux desktop

Meridian targets Ubuntu 24.04 on x86-64. Each archive contains the editor, player, command launcher, two native graphics libraries and license notices. Keep those files together. Open scenes from any working directory. Scenes store relative paths, so copy their referenced assets along with them.

## Run the portable build

Use an X11 or XWayland desktop with a working Vulkan driver. Install the system libraries that are missing. This example uses Ubuntu 24.04 package names. The [SDL runtime](https://packages.ubuntu.com/noble/libsdl2-2.0-0) supplies window and device support. The audio and movie libraries are part of [Ubuntu's FFmpeg distribution](https://packages.ubuntu.com/noble/ffmpeg). The encoder build must include libx264 and AAC for movie export.

```sh
sudo apt install libsdl2-2.0-0 libvulkan1 libpng16-16t64 libjpeg-turbo8 \
    libavformat60 libavcodec60 libavutil58 libswresample4 \
    zenity libglib2.0-bin fonts-dejavu-core fonts-liberation2
sha256sum -c Meridian-0.14.0-linux-x86_64.tar.gz.sha256
tar -xzf Meridian-0.14.0-linux-x86_64.tar.gz
cd Meridian-0.14.0-linux-x86_64
./Meridian
```

The checksum and archive must be in the same directory. If an executable cannot find a library, run `ldd ./Meridian` on the verified build. Keep the `lib` directory beside the executable. A Windows portable project contains a Windows player. To distribute to Linux, open the same source scene in the Linux editor and use **File → Portable project**. Give the recipient the whole folder with its executable bit preserved.

### Display behavior

The editor and player use a Vulkan swap chain when SDL reports a positive refresh rate on each display. Some virtual displays report zero. On those desktops the engine still renders through Vulkan, then copies the completed frame to an SDL window surface. This costs one reusable readback texture and a CPU transfer per displayed frame. Presentation on that path is capped at 60 Hz. Both paths wait for input when idle. Offscreen exports run independently of display refresh.

### Command line

```sh
./meridian-cli schema
./meridian-cli new 3D --view isometric --out Studio.meridian
./meridian-cli inspect Studio.meridian
./meridian-cli render Studio.meridian --width 1280 --height 720 --out Frame.png
./Meridian Studio.meridian
```

Use fresh paths for exports. Scene validation and inspection need no display. Rendering uses SDL video, including command-line and player snapshots. For a virtual display, install `xvfb`, `xauth` and [Mesa's Vulkan drivers](https://packages.ubuntu.com/noble/mesa-vulkan-drivers), then use `xvfb-run -a ./meridian-cli render Studio.meridian --warp --out Software.png`. On Linux the shared `--warp` switch requests Mesa Lavapipe. The report includes `adapter`, `backend` and `software`. On Windows the switch continues to use Microsoft WARP.

## Build from source

The Windows build stays offline. On Linux, fetch the pinned SDK explicitly. The [preparation tool](../tools/prepare-linux.py) verifies SHA-256 before extracting only the needed files into the build folder. CMake does not download dependencies.

```sh
sudo apt install clang cmake ninja-build pkg-config libsdl2-dev libpng-dev libjpeg-dev \
    libavcodec-dev libavformat-dev libavutil-dev libswresample-dev python3
python3 tools/prepare-linux.py build-linux/sdk
CC=clang CXX=clang++ cmake -S . -B build-linux -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-linux --parallel 2
cmake --install build-linux --strip --prefix "$PWD/build-linux/install"
```

The Linux runtime builds native ELF executables. [DXVK Native 2.6.2](https://github.com/doitsujin/dxvk/releases/tag/v2.6.2) implements the engine's D3D11 calls over Vulkan without Wine. Only its x86-64 D3D11 and DXGI shared objects ship. The engine uses [DirectXMath](https://github.com/microsoft/DirectXMath/tree/0d821781da4ed0f20cad4e30e618afab45a08f0f) and a small header that removes its static analysis annotations on Linux. The SDL2 backend matches [Dear ImGui 1.92.5](https://github.com/ocornut/imgui/tree/6d910d5487d11ca567b61c7824b0c78c569d62f0). The vendored rendering backend uses precompiled UI shaders on both platforms.

### Shader changes

Windows compiles the scene and editor programs from HLSL at build time. Linux uses a compressed copy of those bytecode headers bound to the source files and shader compiler helper. Linux builds fail if the inputs have changed. To refresh and check the cache from a Windows build configured in `build`, use PowerShell.

```powershell
cmake --build build --config Release --target meridian-shaders
python tools/shader_cache.py update build/tools/Release/meridian-shader-build.exe
python tools/shader_cache.py compare build/tools/Release/meridian-shader-build.exe
```

Commit the updated `engine/shaders/portable.dxbc` with its inputs. The runtime does not distribute shader source, the compiler or the compressed cache.

## Reproduce desktop and media checks

The desktop tests launch the editor and player in X11, send real key events and capture both windows. They exercise the Performance pane and check whether closing it restores the viewport. The focus check opens a perspective calibration scene, sends **Ctrl+E** and measures the three colored strips in the preview. The [optical test](../tools/check-lens.py) also renders point targets and checks contrast across a decoded 16-frame focus move. See the [0.14 results](release-0.14.0.md) for the measured values.

Use a fresh build configured with `BUILD_TESTING=ON` and the desktop dependencies above. Preserve any prior `results` and `release` directories outside the build directory before repeating validation. The acceptance harness operates on an extracted archive in a temporary directory. It drives only private Xvfb displays. A second check attempts to set a 60 Hz virtual mode. If the virtual server cannot supply it, `results/refresh.log` records that skip.

```sh
sudo apt install ffmpeg binutils mesa-vulkan-drivers xvfb xauth xdotool x11-utils x11-xserver-utils python3-pil
bash tools/test-linux.sh build-linux
```

The harness writes results under `build-linux/results`. A successful run writes a stripped tarball and checksum under `build-linux/release`. The [private Ubuntu workflow](../.github/workflows/linux.yml) can only be started manually on the default branch. Each job is capped at 15 minutes. The Linux checks use a software renderer and dummy audio. Physical GPUs, speakers, gamepads, Wayland-native presentation, other distributions and other CPU architectures require their own checks.

Linux decodes PNG, grayscale and RGB-family 8-bit JPEG, and supported uncompressed or bitfield BMPs. CMYK JPEG and RLE BMP are excluded. Zenity handles file and folder selections. GIO opens an exported folder. Saving uses local UTF-8 paths and same-directory atomic publication. Directory synchronization after a successful rename is best effort. Network filesystems and removable formats can have different rename behavior.
