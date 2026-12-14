# directx-dxc overlay

This is vcpkg's `directx-dxc` port (the same tag, v1.10.2611) with ARM64 Linux added. The Vulkan backend compiles
HLSL at run time with DXC, and Microsoft publishes Linux builds of DXC for x64 only. On ARM64 Linux (a Raspberry Pi 5,
for example) the port takes a DXC that you build from source and point `TORQUE_DXC_ROOT` at. On other platforms the
port works exactly as upstream does.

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
