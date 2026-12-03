# Android ARM64 runtime

VKGL translates desktop OpenGL commands to Vulkan on Android. Rendering artifacts
and low frame rates remain. Exported entry points and reported GL versions do not
establish complete feature support.

## Requirements

- ARM64 Android 7.0 / API 24 or newer with Vulkan and `VK_KHR_maintenance1`.
- Android NDK r29 (`29.0.14206865`).
- For the sample APK: Python 3, JDK 17 and an Android SDK with platform files,
  `aapt`, `zipalign` supporting `-P`, and `apksigner`.

## Build

From the repository root in PowerShell, with `ANDROID_NDK_HOME`,
`ANDROID_HOME` and `JAVA_HOME` pointing to the installed tools:

```powershell
& "$env:ANDROID_NDK_HOME/ndk-build.cmd" `
  NDK_PROJECT_PATH=. APP_BUILD_SCRIPT=./Android.mk `
  NDK_APPLICATION_MK=./Application.mk -j8

python tools/build_smoke.py --sdk "$env:ANDROID_HOME" `
  --ndk "$env:ANDROID_NDK_HOME" --jdk "$env:JAVA_HOME"
```

On Linux/macOS, invoke the NDK's `ndk-build` executable with the same make
arguments. The sample packager selects the newest installed SDK platform and
build tools.

| Output | Purpose |
| --- | --- |
| `libs/arm64-v8a/libVKGL32.so` | GL entry points, native EGL implementation and Vulkan backend |
| `libs/arm64-v8a/libVKGL32_EGL.so` | Public EGL forwarding entry points |
| `libs/arm64-v8a/libc++_shared.so` | C++ runtime for the default build |
| `build/smoke/vkgl-smoke.apk` | Signed debug NativeActivity sample |

Package all three shared libraries from the default build together. Hosts with
an existing C++ runtime can use the isolated static-runtime build described in
[ANDROID_BRIDGE.md](ANDROID_BRIDGE.md).

## Native integration

[ANDROID_BRIDGE.md](ANDROID_BRIDGE.md) describes library loading, procedure
resolution, EGL configuration, thread ownership, native window lifetime and the
PGW bridge callbacks. Use desktop GL headers from `include/Khronos/GL`.

## Checks

The host regressions require a C++17 compiler. For example, in a Visual Studio
developer command prompt:

```bat
if not exist build mkdir build
cl /nologo /std:c++17 /EHsc /Iinclude tests\render_state_test.cpp /Febuild\render-state-test.exe /Fobuild\render-state-test.obj
build\render-state-test.exe
cl /nologo /std:c++17 /EHsc /Iinclude tests\texture_upload_test.cpp /Febuild\texture-upload-test.exe /Fobuild\texture-upload-test.obj
build\texture-upload-test.exe
```

These cover geometry bounds, shader rewriting, uniform packing, submission and
draw batching, and pixel upload conversion.

Install and run the native sample with SDK platform tools:

```powershell
& "$env:ANDROID_HOME/platform-tools/adb.exe" install -r build/smoke/vkgl-smoke.apk
& "$env:ANDROID_HOME/platform-tools/adb.exe" shell am start -n org.vkgl.smoke/android.app.NativeActivity
& "$env:ANDROID_HOME/platform-tools/adb.exe" logcat -s VKGLSmoke:I
```

The sample exercises clear/draw, texture and PBO uploads, framebuffer attachments,
buffer mapping, shader reuse, vertex inputs, uniform/sampler snapshots and EGL
lifecycle. Its `PASS` markers record API completion; inspect rendered output
separately. Uniform/scissor and ordered-upload visual checks currently fail with
black output. GPU synchronization and GL/EGL conformance have not been validated.

## Runtime limits and diagnostics

- The EGL layer supports a desktop OpenGL window subset: RGBA8, depth24/stencil8,
  no MSAA, identical draw/read surfaces and FIFO presentation at interval 1.
  Shared contexts, OpenGL ES, pbuffers, pixmaps and surfaceless rendering are
  unsupported. The PGW bridge permits one window context.
- Basic 2D/rectangle uploads support unsigned-byte R/RG/RGB/RGBA and BGR/BGRA,
  plus packed unsigned 8:8:8:8 RGBA/BGRA. Client data is copied before returning
  and queued in draw order. PBO reads synchronize with pending backend work.
- Texture readback, mipmap generation, compatibility rendering and many inherited
  GL entry points remain incomplete. Complex shaders, resize/orientation changes
  and device loss require further validation.
- Low-frequency stderr records use `[VKGL perf]`, `[VKGL frames]`, `[VKGL slow]`
  and `[VKGL wait]`. CPU timings and frontend swap counts are not GPU timings.
- `VKGL_TRACE=1` in the NDK build enables per-call `VKGLTrace` logging and adds
  substantial overhead. Leave it disabled for performance measurements.

After changing the EGL entry point set, regenerate both dispatch tables with
`python tools/generate_egl_dispatch.py`.
