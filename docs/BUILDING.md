# Building ProtoVirtuo

The same source builds for macOS, Windows, Linux, iOS and Android through
SDL3. Desktop builds can use system packages. Mobile builds compile SDL3 and
SDL3_ttf from source next to the app.

The product display name is **ProtoVirtuo**. The executable, app bundle, repository
and download filenames still carry `designElectronics` in this slice; renaming
them is tracked in [BRAND_RENAME.md](BRAND_RENAME.md). Build commands below use
the current binary and bundle paths.

## Desktop

### macOS
```sh
brew install cmake sdl3 sdl3_ttf
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
open build/designElectronics.app
```
The bundle registers `.dez` and `.dezpart`, so double-clicking a project in
Finder opens it.

### Linux
Use your distribution's SDL3 packages if it has them; otherwise vendor SDL
(below). Then:
```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j
sudo cmake --install build      # installs the .desktop file + MIME type for .dez
```

### Windows (MSVC)
Install SDL3 and SDL3_ttf with vcpkg (`vcpkg install sdl3 sdl3-ttf`), or vendor them:
```bat
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake
cmake --build build --config Release
```

No vcpkg? An unpacked SDL3 SDK works too — point CMake at the two folders
(the build copies `SDL3.dll` and `SDL3_ttf.dll` next to the exe):
```bat
cmake -S . -B build -DCMAKE_PREFIX_PATH="C:\path\to\SDL3-3.x;C:\path\to\SDL3_ttf-3.x"
cmake --build build --config Release
```

The `build/` folder is a scratch directory: it is git-ignored, and every push is
built on GitHub Actions (`.github/workflows/build.yml`), which publishes the
macOS, Windows and Linux downloads when a `v*` tag is pushed. Delete `build/`
whenever you want a clean slate — nothing in it is needed by the repo.

### Releases

The downloads are built in CI, not on your machine:

```sh
git tag -a v0.3.0 -m "ProtoVirtuo 0.3.0"
git push origin v0.3.0
```

That runs the three builds and creates a GitHub release with the archives
attached. To publish without pushing a tag, start the workflow by hand
(**Actions ▸ Build ▸ Run workflow**) and type the tag name in the `release`
field — the run builds every platform and creates the release for that commit.
Leave the field empty to only build (the archives stay as workflow artifacts).
The release text comes from `.github/release-notes.md`, so update it before
tagging.

### Vendoring SDL (any platform)
```sh
git clone --depth 1 -b release-3.4.x https://github.com/libsdl-org/SDL.git external/SDL
git clone --depth 1 --recursive -b release-3.2.x https://github.com/libsdl-org/SDL_ttf.git external/SDL_ttf
cmake -S . -B build -DDE_VENDOR_SDL=ON && cmake --build build -j
```

## iOS / iPadOS

```sh
# vendor SDL first (see above)
cmake -S . -B build-ios -G Xcode -DCMAKE_SYSTEM_NAME=iOS \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0 -DDE_VENDOR_SDL=ON
open build-ios/designElectronics.xcodeproj
```
Pick your signing team in Xcode and run on a device or simulator.

* `platform/apple/Info.plist.in` turns on **File Sharing** and *open in place*,
  so saved `.dez` files show up in the Files app under *ProtoVirtuo*. From
  there you can share them through AirDrop, Messages, Mail and so on.
* Opening a `.dez` attachment from another app launches ProtoVirtuo. SDL
  delivers the file as a drop event and the app loads it.

## Android

SDL ships a ready-made Gradle project. Wrap the app like this:

```sh
# vendor SDL first (see above)
cp -r external/SDL/android-project android
cd android
ln -s ../.. app/jni/designElectronics          # this repo
ln -s ../../external/SDL app/jni/SDL
ln -s ../../external/SDL_ttf app/jni/SDL_ttf
mkdir -p app/src/main/assets/fonts && cp ../assets/fonts/* app/src/main/assets/fonts/
```

1. In `app/jni/CMakeLists.txt`, add the SDL, SDL_ttf and designElectronics
   subdirectories. Our CMake builds a `main` shared library when `ANDROID` is
   set, which is what `SDLActivity` loads.
2. In `app/build.gradle`, set `applicationId "org.designelectronics.app"`.
3. Merge `platform/android/AndroidManifest-snippet.xml` into
   `app/src/main/AndroidManifest.xml` so `.dez` files open in the app.
4. `./gradlew installDebug`

On Android the system file picker handles **Save / Share** and **Open**
(SDL3 dialogs return `content://` URIs, which the app reads and writes
directly). Saving to Google Drive, sending through a messenger and so on work
from there.

## Compatibility and migration status

This section records what is intentionally *not* renamed yet. It is updated in
lockstep with [BRAND_RENAME.md](BRAND_RENAME.md); treat that file as the
evidence-backed inventory.

- **Display only, changed here:** `platform/apple/Info.plist.in`
  (`CFBundleDisplayName`, `CFBundleTypeName`, `UTTypeDescription`), the Linux
  `.desktop` `Name`/`Comment`, the MIME XML `<comment>` elements and the
  `platform/android` comment. No build step changes.
- **Kept for compatibility:** the executable and bundle name
  (`designElectronics`), `org.designelectronics.app`, the Gradle
  `applicationId`, `org.designelectronics.project|part` UTI identifiers,
  `application/x-designelectronics*` MIME types, `.dez`/`.dezpart`, legacy
  `format: designElectronics` projects, `DE_*`/`PV_*` environment variables,
  the user data directory and the MCP bridge identity.
- **Needs a separately authorized remote migration:** GitHub repository name,
  Pages/share URLs under `https://LeonhardtHUST.github.io/designElectronics/`,
  release asset filenames (`designElectronics-macOS.zip`, …), web artifacts
  (`designElectronics.js/.wasm/.data`) and the app/MCP `serverInfo` name. Those
  live in `CMakeLists.txt`, `src/` and repository settings, outside this
  documentation/platform lease.
- **Legacy projects:** the legacy export writes version 3 with
  `"format": "designElectronics"` and `"app": "designElectronics …"`; the
  current format writes version 4 with `"format": "ProtoVirtuo"`. Readers
  accept both, so old files keep opening and old builds refuse v4 instead of
  silently misreading it.

## Command-line options

```
designElectronics [project.dez]
designElectronics --selftest                 # headless tests, non-zero exit on failure
designElectronics --export-examples DIR      # write built-in examples as .dez
designElectronics --screenshot out.png [--example N] [--view bb|sch|pcb] [--sim]
                  [--autoroute] [--size WxH] [--drawer parts|inspector] [--select N]
                  [--events "frame:d|m|u:x:y,…"]   # scripted pointer events for UI tests
```

## App icon

The logo is drawn in code (`src/logo.cpp`). After changing it, regenerate the
icon files:

```sh
DE=./build/designElectronics.app/Contents/MacOS/designElectronics   # or ./build/designElectronics
$DE --export-logo /tmp/de-icon          # logo.svg + icon_16 … icon_1024.png
cp /tmp/de-icon/logo.svg /tmp/de-icon/icon_256.png /tmp/de-icon/icon_512.png /tmp/de-icon/icon_1024.png assets/icon/
# macOS .icns
mkdir -p AppIcon.iconset
for s in 16 32 128 256 512; do
  cp /tmp/de-icon/icon_$s.png AppIcon.iconset/icon_${s}x${s}.png
  cp /tmp/de-icon/icon_$((s*2)).png AppIcon.iconset/icon_${s}x${s}@2x.png
done
iconutil -c icns AppIcon.iconset -o platform/apple/AppIcon.icns && rm -r AppIcon.iconset
```
