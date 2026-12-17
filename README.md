# Torque3D

## This fork: Vulkan renderer for Linux

This is [OmegaMinus1/Torque3D](https://github.com/OmegaMinus1/Torque3D), a fork of [TorqueGameEngines/Torque3D](https://github.com/TorqueGameEngines/Torque3D). The branch [`vulkan/m0-shader-prep`](https://github.com/OmegaMinus1/Torque3D/tree/vulkan/m0-shader-prep) adds a Vulkan renderer, which on Linux is built and used by default. OpenGL is still built alongside it, and the engine falls back to OpenGL on machines without a Vulkan driver.

* **What works, and what doesn't yet:** [`Engine/source/gfx/Vulkan/STATUS.md`](Engine/source/gfx/Vulkan/STATUS.md) compares the backend with D3D11 and GL, call by call, and records what has been measured.
* **Tested on:** AMD on Linux (RADV), and an NVIDIA RTX 5060 on Windows 11 (Vulkan and D3D12). Intel and the other NVIDIA and AMD cards come next.
* **Windows:** Vulkan and a Direct3D 12 renderer with DXR, with D3D11 kept as the fallback. [`Engine/source/gfx/D3D12/STATUS.md`](Engine/source/gfx/D3D12/STATUS.md) says what the D3D12 renderer does and how it compares with D3D11 and Vulkan.
* **Script documentation (unofficial):** [basv.dev/Torque3D/Docs/Unofficial](https://basv.dev/Torque3D/Docs/Unofficial/), a reference for every class, function and global the scripts can reach, generated from this fork with `exportScriptAPI()` and `Tools/docgen`.
* **Build it:** see [Building on Linux](#building-on-linux), [Building on Windows](#building-on-windows) or [Building on macOS](#building-on-macos-apple-silicon) below; check the [requirements](#requirements-for-this-fork) first.
* **Demo levels and test harness:** a separate repository, private, by invitation only. Ask the fork's owner for access.

This fork follows upstream Torque3D's roadmap and doesn't open pull requests against it unless the maintainers ask.

## Requirements for this fork

**To build (Linux):**
* A 64-bit x86 Linux distribution. Tested on Ubuntu 26.04 (GCC 15, CMake 4.2); Debian, Fedora and Arch package lists are below.
* CMake 3.21 or newer and a C++17 compiler (GCC or Clang).
* An internet connection for the first configure, which fetches vcpkg and the libraries it builds (Vulkan headers, the DXC shader compiler, audio libraries). Allow a few GB of disk for the build folder.

**To run on Vulkan:**
* A Vulkan 1.3 driver with dynamic rendering, synchronization2 and timeline semaphores: recent Mesa (RADV for AMD, ANV for Intel) or NVIDIA's own driver. Without one the game falls back to OpenGL.

**For ray tracing and the path traced view** (optional, turned off when missing):
* A GPU and driver with `VK_KHR_acceleration_structure` and `VK_KHR_ray_query`: for example AMD RX 6000 or newer, NVIDIA RTX 20 series or newer, Intel Arc.
* Verified so far on an AMD RX 7600S (RADV) only; NVIDIA runs start this month.

**macOS (Apple silicon):** a native Metal renderer with ray tracing, built and tested on an M5 with macOS 26.6 and Xcode 26.6; OpenGL is still built alongside. Build steps are under [Building on macOS](#building-on-macos-apple-silicon) below.

**Windows:** Windows 10 or 11, 64-bit; Visual Studio 2026 to build. Build steps are under [Building on Windows](#building-on-windows) below. The game picks its renderer at start:
* **Vulkan** where there is a Vulkan 1.3 driver (current NVIDIA, AMD and Intel drivers have one), with ray tracing on GPUs that support it, as on Linux.
* Otherwise **Direct3D 12 with ray tracing (DXR)**, on GPUs that pass the ray tracing gate: feature level 12_1, DXR tier 1.1, shader model 6.6 and resource binding tier 3. That means NVIDIA RTX 20 series or newer, AMD RX 6000 or newer, Intel Arc, on Windows 11 or a recent Windows 10 with current drivers.
* Otherwise **Direct3D 11**, unchanged from upstream, without ray tracing; then OpenGL.

Pick a renderer in Options → Video ("Auto" is the default) or with `-vulkan`, `-d3d12`, `-d3d11` or `-opengl`. A renderer that can't run on the machine (a D3D12 choice on a GPU that fails the gate, say) logs why and falls back to the automatic choice.

---

*Below: upstream Torque3D's own README, with this fork's Linux build steps.*

MIT Licensed Open Source version of [Torque3D](https://torque3d.org) from [GarageGames](http://www.garagegames.com)

[![GitHub tag](https://img.shields.io/github/tag/TorqueGameEngines/Torque3D.svg)](https://github.com/TorqueGameEngines/Torque3D/tags)
[![GitHub release](https://img.shields.io/github/release/TorqueGameEngines/Torque3D.svg)](https://github.com/TorqueGameEngines/Torque3D/releases/latest)
[![Github All Releases](https://img.shields.io/github/downloads/TorqueGameEngines/Torque3D/total.svg)](https://github.com/TorqueGameEngines/Torque3D/releases/latest)

[![Discord](https://img.shields.io/badge/Discord%20-%237289DA.svg?&logo=discord&logoColor=white)](https://discord.com/invite/qdAZxT4)
[![IRC](https://img.shields.io/badge/irc-%23garagegames-green.svg)](https://kiwiirc.com/client/irc.maxgaming.net/?nick=wiki_user|?#garagegames) 

**Build Status:**

[![Windows Build](https://github.com/TorqueGameEngines/Torque3D/actions/workflows/build-windows-msvc.yml/badge.svg)](https://github.com/TorqueGameEngines/Torque3D/actions/workflows/build-windows-msvc.yml)

[![Linux Build](https://github.com/TorqueGameEngines/Torque3D/actions/workflows/build-linux-gcc.yml/badge.svg)](https://github.com/TorqueGameEngines/Torque3D/actions/workflows/build-linux-gcc.yml)

[![MacOSX Build](https://github.com/TorqueGameEngines/Torque3D/actions/workflows/build-macos-clang.yml/badge.svg)](https://github.com/TorqueGameEngines/Torque3D/actions/workflows/build-macos-clang.yml)



## More Information

* [Homepage](https://torque3d.org)
* [Torque 3D wiki](http://wiki.torque3d.org)
* [Community forum](https://torque3d.org/forums)
* [Roadmap](https://github.com/orgs/TorqueGameEngines/projects/1)
* [Binaries](https://github.com/TorqueGameEngines/Torque3D-Binaries)
* [Guide Docs](https://docs.torque3d.org/)
* [Reference Docs](https://reference.torque3d.org/)
* [Work Blog](https://torque3d.org/blogs/blog/1-work-blog/)

**Extras:**
[Torque3D Resources](https://github.com/Torque3DResources) | [Awesome Torque3D](https://github.com/TorqueGameEngines/awesome-torque3d)

## Pre-compiled Version

In addition to GitHub we also have a couple of pre-packaged files for you to download if you would prefer to not compile the code yourself.
They are available from the [Torque3D Binaries](https://github.com/TorqueGameEngines/Torque3D-Binaries) repo.

## Building on Linux

**1. Install the build tools and system libraries.** Debian and Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build git curl zip unzip tar pkg-config \
    libfreetype-dev libx11-dev libxext-dev libxft-dev libasound2-dev libgtk-3-dev \
    libwayland-dev libxkbcommon-dev wayland-protocols libxrandr-dev libxcursor-dev libxi-dev \
    libxinerama-dev libxss-dev libpipewire-0.3-dev libpulse-dev libdbus-1-dev libudev-dev
```

Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build git curl zip unzip tar pkgconf-pkg-config \
    freetype-devel libX11-devel libXext-devel libXft-devel alsa-lib-devel gtk3-devel \
    wayland-devel libxkbcommon-devel wayland-protocols-devel libXrandr-devel libXcursor-devel libXi-devel \
    libXinerama-devel libXScrnSaver-devel pipewire-devel pulseaudio-libs-devel dbus-devel systemd-devel
```

Arch:

```bash
sudo pacman -S --needed base-devel cmake ninja git curl zip unzip tar pkgconf \
    freetype2 libx11 libxext libxft alsa-lib gtk3 wayland libxkbcommon wayland-protocols \
    libxrandr libxcursor libxi libxinerama libxss pipewire libpulse dbus systemd-libs
```

The first line of each list (up to `libgtk-3-dev` or its equivalent) is required; the rest add Wayland, PipeWire and PulseAudio sound, several monitors and controller hot plugging. If something is missing, configuring stops early and names the packages to install.

**2. Configure and build** from the repository's root:

```bash
cmake --preset linux
cmake --build --preset linux
```

The first configure fetches [vcpkg](https://vcpkg.io) into `build/vcpkg` and builds the audio libraries with it, which takes a few minutes; set the `VCPKG_ROOT` environment variable to use a vcpkg you already have. The presets are:

| Preset | Build |
|---|---|
| `linux` | Optimised with debug info, Vulkan and OpenGL |
| `linux-debug` | Debug, Vulkan and OpenGL |
| `linux-vulkan`, `linux-vulkan-debug` | The same builds (Vulkan is on by default on Linux); kept for existing scripts |

Each builds in `build/<preset>`. Without presets, pass `-DTORQUE_APP_NAME=<name>` to `cmake`; `-DTORQUE_VULKAN=OFF` leaves the Vulkan renderer out.

**3. Run.** The game, with the libraries it needs next to it, is in `My Projects/Torque3D/game` (`My Projects/<TORQUE_APP_NAME>/game` without presets); the folder can be moved and run from anywhere:

```bash
"My Projects/Torque3D/game/Torque3D"
```

It starts on Vulkan, which needs a Vulkan driver (`mesa-vulkan-drivers` on Debian and Ubuntu, or your GPU vendor's); without one it falls back to OpenGL. Pick the renderer in Options → Video, or on the command line with `-vulkan` or `-opengl`.

## Building on Windows

**1. Install the tools:** Visual Studio 2026 with the "Desktop development with C++" workload, CMake 3.21 or newer (Visual Studio's own works) and Git.

**2. Configure and build** from the repository's root, in a Developer PowerShell:

```powershell
cmake --preset windows
cmake --build --preset windows
```

The first configure fetches vcpkg into `build/vcpkg` and builds the libraries, including the DXC shader compiler, which takes a while. The configure preset `windows` builds Vulkan, D3D12, D3D11 and OpenGL into one executable in `build/windows`. The build presets are `windows` (optimised with debug info), `windows-release` and `windows-debug`.

**3. Run** the game in `My Projects/Torque3D/game`: `Torque3D.exe` from `windows-release`, `Torque3D_OPTIMIZEDDEBUG.exe` from `windows`, `Torque3D_DEBUG.exe` from `windows-debug`. For debugging D3D12, set `TORQUE_D3D12_DEBUG=1` for the debug layer and DRED, or `=2` to add GPU-based validation; messages go to the console log.

## Building on macOS (Apple silicon)

**1. Install the tools:** Xcode (with its command line tools, `xcode-select --install`), [CMake](https://cmake.org/download/) 3.21 or newer, Ninja and pkg-config. With [Homebrew](https://brew.sh):

```bash
brew install cmake ninja pkgconf
```

**2. Build the DXC shader compiler.** The Metal renderer compiles the engine's HLSL at run time with DXC, and Microsoft publishes no DXC for macOS, so build it once from source. It takes about 25 minutes on an M5:

```bash
git clone --depth 1 --branch v1.10.2611 --recurse-submodules --shallow-submodules \
    https://github.com/microsoft/DirectXShaderCompiler.git dxc-src
cmake -S dxc-src -B dxc-build -G Ninja -C dxc-src/cmake/caches/PredefinedParams.cmake \
    -DCMAKE_BUILD_TYPE=Release -DSPIRV_BUILD_TESTS=OFF -DLLVM_INCLUDE_TESTS=OFF \
    -DCLANG_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF
ninja -C dxc-build dxc dxcompiler dxildll
mkdir -p dxc/include/dxc dxc/lib dxc/bin
cp dxc-src/include/dxc/{dxcapi.h,dxcerrors.h,dxcisense.h,WinAdapter.h} dxc/include/dxc/
cp -L dxc-build/lib/libdxcompiler.dylib dxc-build/lib/libdxil.dylib dxc/lib/
cp dxc-build/bin/dxc dxc/bin/
```

Keep the `dxc` folder; the next step points at it. More on this in [`Tools/CMake/vcpkg/ports/directx-dxc/README.md`](Tools/CMake/vcpkg/ports/directx-dxc/README.md).

**3. Configure and build** from the repository's root, with the full path to that `dxc` folder:

```bash
cmake -S . -B build-mac -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DTORQUE_APP_NAME=Torque3D \
    -DTORQUE_METAL=ON -DTORQUE_DXC_ROOT=/full/path/to/dxc
cmake --build build-mac
```

The first configure fetches vcpkg into `build-mac/vcpkg` and builds the libraries the engine needs with it, which takes a while.

**4. Run** with `-metal`; without it the game starts on OpenGL:

```bash
open "My Projects/Torque3D/game/Torque3D.app" --args -metal
```

The app runs from its own copy of the game folder, in `Torque3D.app/Contents/Resources`, made when it is built. Ninja copies the folder again only when the folder itself changes, so after editing scripts or shaders in `My Projects/Torque3D/game`, delete `Torque3D.app` and build again. The Metal renderer's state, what's done and what isn't, is in [`Engine/source/gfx/Metal/STATUS.md`](Engine/source/gfx/Metal/STATUS.md).

### Legacy Links
* [Legacy Repository](https://github.com/GarageGames/Torque3D)
* [GarageGames forum](http://www.garagegames.com/community/forums)
* [GarageGames professional services](http://services.garagegames.com/)
* [Project Manager repository](https://github.com/GarageGames/Torque3D-ProjectManager)
* [Offline documentation repository](https://github.com/Torque3D-GameEngine/Torque3D-Documentation)

# License 

All assets and code are under the [![license](https://img.shields.io/github/license/GarageGames/Torque3D.svg)](https://github.com/GarageGames/Torque3D/blob/master/LICENSE.md)
