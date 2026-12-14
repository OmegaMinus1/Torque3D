# directx-dxc overlay

This is vcpkg's `directx-dxc` port (the same tag, v1.10.2611) with ARM64 Linux and macOS added. The Vulkan and
Metal backends compile HLSL at run time with DXC, and Microsoft publishes builds of DXC for Windows and x64 Linux
only. On ARM64 Linux (a Raspberry Pi 5, for example) and on macOS (Apple silicon) the port takes a DXC that you build
from source and point `TORQUE_DXC_ROOT` at. On other platforms the port works exactly as upstream does.

## Building DXC on ARM64 Linux

About 45 minutes on a Pi 5 (4 cores, 16 GB). Use the same tag as `DIRECTX_DXC_TAG` in `portfile.cmake`.

```bash
git clone --depth 1 --branch v1.10.2611 --recurse-submodules --shallow-submodules \
    https://github.com/microsoft/DirectXShaderCompiler.git dxc-src
cmake -S dxc-src -B dxc-build -G Ninja -C dxc-src/cmake/caches/PredefinedParams.cmake \
    -DCMAKE_BUILD_TYPE=Release -DSPIRV_BUILD_TESTS=OFF -DLLVM_INCLUDE_TESTS=OFF \
    -DCLANG_INCLUDE_TESTS=OFF -DHLSL_INCLUDE_TESTS=OFF
ninja -C dxc-build dxc dxcompiler dxildll
```

Then gather it in the layout the port reads:

```bash
mkdir -p dxc/include/dxc dxc/lib dxc/bin
cp dxc-src/include/dxc/{dxcapi.h,dxcerrors.h,dxcisense.h,WinAdapter.h} dxc/include/dxc/
cp -L dxc-build/lib/libdxcompiler.so dxc-build/lib/libdxil.so dxc/lib/
cp dxc-build/bin/dxc dxc/bin/
```

Then configure Torque3D with `-DTORQUE_DXC_ROOT=/full/path/to/dxc`.

## Building DXC on macOS

The same steps, with the libraries ending in `.dylib`. About 25 minutes on an M5. Needs Xcode's command line tools,
CMake and Ninja.

```bash
ninja -C dxc-build dxc dxcompiler dxildll
mkdir -p dxc/include/dxc dxc/lib dxc/bin
cp dxc-src/include/dxc/{dxcapi.h,dxcerrors.h,dxcisense.h,WinAdapter.h} dxc/include/dxc/
cp -L dxc-build/lib/libdxcompiler.dylib dxc-build/lib/libdxil.dylib dxc/lib/
cp dxc-build/bin/dxc dxc/bin/
```

`libdxcompiler.dylib` keeps its `@rpath/` install name. The build copies it into the app's `Contents/Frameworks`,
which the executable's rpath points at. Configure with `-DTORQUE_METAL=ON -DTORQUE_DXC_ROOT=/full/path/to/dxc`.
