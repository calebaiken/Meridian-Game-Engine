#!/usr/bin/env bash
# Run from the repository root after building with the native Linux toolchain.
# Temporary scenes, inputs, and X11 instances are isolated from the desktop.
set -euo pipefail
build=$(realpath "${1:-build-linux}")
version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build/CMakeCache.txt")
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Missing configured version" >&2; exit 2; }
name="Meridian-$version-linux-x86_64"
release="$build/release"
results="$build/results"
if [[ -e "$results" || -e "$release" ]]; then
    echo "Preserve or move the prior results and release directories before running again." >&2
    exit 2
fi
mkdir "$results"
stage=$(mktemp -d "$build/stage.XXXXXXXX")
trap '[[ "$stage" == "$build"/stage.???????? ]] && rm -rf -- "$stage"' EXIT
package="$stage/$name"
archive="$stage/$name.tar.gz"
cmake --install "$build" --strip --prefix "$package"
find "$package" -type f -printf '%s %P\n' | sort -k2 | tee "$results/files.txt"

failed=0
for program in Meridian MeridianPlayer meridian-cli; do
    if [[ "$program" != meridian-cli ]]; then
        # Direct and indirect DXVK dependencies must resolve beside the GUI executable.
        LC_ALL=C readelf -dW "$package/$program" > "$results/$program.dynamic"
        paths=$(awk '/\((RUNPATH|RPATH)\)/ {print $2, $NF}' "$results/$program.dynamic")
        [[ "$paths" == '(RPATH) [$ORIGIN/lib]' ]] || { echo "Unexpected $program library search path: $paths" >&2; failed=1; }
    fi
    ldd "$package/$program" | tee "$results/$program.ldd"
    if grep -q 'not found' "$results/$program.ldd"; then exit 1; fi
done
tar --sort=name --mtime="@${SOURCE_DATE_EPOCH:-0}" --owner=0 --group=0 --numeric-owner \
    -C "$stage" -czf "$archive" "$name"
export XDG_RUNTIME_DIR="$stage/xdg"
install -d -m 700 "$XDG_RUNTIME_DIR"
export SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=x11 MERIDIAN_PRIVATE_DISPLAY=1 LP_NUM_THREADS=2
driver=$(find /usr/share/vulkan/icd.d -maxdepth 1 -name 'lvp_icd*.json' -print -quit)
[[ -n "$driver" ]] || { echo 'Mesa Lavapipe ICD required for validation' >&2; exit 1; }
export VK_DRIVER_FILES="$driver" VK_ICD_FILENAMES="$driver"
display=(xvfb-run -a -s '-screen 0 1600x1000x24 -nolisten tcp')
ctest --test-dir "$build" -C Release --no-tests=error --output-on-failure -V \
    --output-junit "$results/ctest.xml" 2>&1 | tee "$results/ctest.log" || failed=1
timeout 120s "${display[@]}" /usr/bin/python3 -B tests/linux-acceptance.py "$archive" \
    --output "$results/desktop" 2>&1 | tee "$results/desktop.log" || failed=1
timeout 120s xvfb-run -a -s '-screen 0 1600x1000x24 -nolisten tcp -noreset' \
    bash tests/linux-refresh.sh "$archive" "$results/refresh" 2>&1 | tee "$results/refresh.log" || failed=1
timeout 75s "${display[@]}" /usr/bin/python3 -B tools/check-views.py "$package/meridian-cli" \
    "$results/views" 2>&1 | tee "$results/views.log" || failed=1
timeout 120s "${display[@]}" /usr/bin/python3 -B tools/check-exposure.py "$package/meridian-cli" \
    2>&1 | tee "$results/exposure.log" || failed=1
timeout 90s "${display[@]}" /usr/bin/python3 -B tests/lens-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/lens-cli.log" || failed=1
timeout 120s "${display[@]}" /usr/bin/python3 -B tests/crossfade-cli.py "$package/meridian-cli" --render \
    2>&1 | tee "$results/crossfade-render.log" || failed=1
timeout 90s /usr/bin/python3 -B tests/audio-envelope-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/audio-envelope-cli.log" || failed=1
timeout 90s /usr/bin/python3 -B tests/pcm-edges-cli.py --cli "$package/meridian-cli" --padding \
    2>&1 | tee "$results/pcm-edges-cli.log" || failed=1
timeout 150s /usr/bin/python3 -B tests/aac-import-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/aac-import-cli.log" || failed=1
timeout 240s "${display[@]}" /usr/bin/python3 -B tests/movie-clock-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/movie-clock-cli.log" || failed=1
timeout 180s "${display[@]}" /usr/bin/python3 -B tests/audio-tail-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/audio-tail-cli.log" || failed=1
timeout 120s "${display[@]}" /usr/bin/python3 -B tests/audio-envelope-cli.py "$package/meridian-cli" --render \
    2>&1 | tee "$results/audio-envelope-render.log" || failed=1
timeout 180s "${display[@]}" /usr/bin/python3 -B tests/spatial-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/spatial-cli.log" || failed=1
timeout 120s "${display[@]}" /usr/bin/python3 -B tests/profile-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/profile-cli.log" || failed=1
timeout 60s /usr/bin/python3 -B tests/cast-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/cast-cli.log" || failed=1
timeout 90s /usr/bin/python3 -B tests/cast-batch-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/cast-batch-cli.log" || failed=1
timeout 60s /usr/bin/python3 -B tests/bevel-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/bevel-cli.log" || failed=1
timeout 60s /usr/bin/python3 -B tests/gravity-scale-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/gravity-scale-cli.log" || failed=1
timeout 60s /usr/bin/python3 -B tests/crossfade-cli.py "$package/meridian-cli" \
    2>&1 | tee "$results/crossfade-cli.log" || failed=1
timeout 90s "${display[@]}" /usr/bin/python3 -B tools/check-lens.py "$package/meridian-cli" \
    "$results/optics" 2>&1 | tee "$results/optics.log" || failed=1
if ((failed)); then echo 'Native validation failed. No release published.' >&2; exit 1; fi
mkdir "$release"
cp -- "$archive" "$release/$name.tar.gz"
(cd "$release" && sha256sum "$name.tar.gz" | tee "$name.tar.gz.sha256")
