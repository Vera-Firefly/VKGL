# Android native bridge integration

The bridge owns library loading, EGL handles and native window transitions.
VKGL provides desktop GL over Vulkan through `libVKGL32.so`; the public EGL shim
is `libVKGL32_EGL.so`. Build prerequisites and feature limits are listed in
[BUILD_ANDROID.md](BUILD_ANDROID.md).

## Load and resolve

Load VKGL by its absolute installed path and obtain its resolver from that
library handle:

```c
#include <dlfcn.h>
#include <stdbool.h>

typedef void *(*vkgl_resolver_t)(const char *);
void *library = dlopen(vkgl_library_path, RTLD_NOW | RTLD_LOCAL);
if (!library) return false;
vkgl_resolver_t resolve = (vkgl_resolver_t)dlsym(library, "vkglGetProcAddress");
if (!resolve) return false;
```

Resolve every EGL and GL function used by the bridge through `resolve`, casting
to the corresponding prototype from the EGL/desktop GL headers. Reject missing
required entry points. `vkglGetProcAddress` has the C ABI `void *(const char *)`.
For example:

```c
#include <EGL/egl.h>
#include <EGL/eglext.h>

PFNEGLGETDISPLAYPROC get_display = (PFNEGLGETDISPLAYPROC)resolve("eglGetDisplay");
PFNEGLINITIALIZEPROC initialize = (PFNEGLINITIALIZEPROC)resolve("eglInitialize");
if (!get_display || !initialize) return false;
EGLDisplay display = get_display(EGL_DEFAULT_DISPLAY);
if (display == EGL_NO_DISPLAY || !initialize(display, NULL, NULL)) return false;
```

Use VKGL's resolver exclusively for this context. Process-wide symbol lookup can
return Android GLES/EGL entry points with incompatible context state. Keep the
DSO loaded while any EGL handle, queued work or cached function pointer exists.
Some exported GL entry points are stubs, so a non-null address is not a feature
support check.

## Create the window binding

On the rendering thread:

1. Call `eglGetDisplay(EGL_DEFAULT_DISPLAY)` and `eglInitialize`.
2. Call `eglBindAPI(EGL_OPENGL_API)` on each thread that creates or binds a context.
3. Call `eglChooseConfig` with the attributes below. Require one matching config,
   then query `EGL_NATIVE_VISUAL_ID` with `eglGetConfigAttrib`.
4. Call `eglCreateContext(display, config, EGL_NO_CONTEXT, context_attrs)`.
5. Retain a live `ANativeWindow *`. Call
   `ANativeWindow_setBuffersGeometry(window, 0, 0, visual_id)` and
   `eglCreateWindowSurface(display, config, window, NULL)`.
6. Call `eglMakeCurrent(display, surface, surface, context)` and then resolve GL
   procedures for the consumer. Use `eglSwapBuffers(display, surface)` to present.

```c
const EGLint config_attrs[] = {
    EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
    EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
    EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
    EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
    EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
    EGL_NONE
};
const EGLint context_attrs[] = {
    EGL_CONTEXT_MAJOR_VERSION_KHR, 3,
    EGL_CONTEXT_MINOR_VERSION_KHR, 2,
    EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR,
    EGL_NONE
};
```

Every `egl*` call above refers to the function resolved from VKGL. Check each
return value and collect `eglGetError` from the same resolver on failure. The
actual config is RGBA8 with depth24/stencil8. Set the GL viewport/scissor for the
current target dimensions. Presentation uses FIFO; request swap interval 1.

## Window lifetime and threading

Queue window changes from the UI thread to the rendering thread under a mutex.
Acquire a reference with `ANativeWindow_acquire` when queuing a window; release
the old pending reference when replacing it. Track a generation counter so a
new native window can be consumed even when its address is reused.

On the rendering thread, before replacing an active surface, call
`eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT)` and
destroy the old EGL surface. Release the bridge's old native window reference,
retain the replacement, create its EGL surface, and bind the existing context.
A queued null window suspends rendering until a replacement is available.
Do not issue GL commands while no context is current.

A context and surface may be current on only one thread at a time. Unbind on the
old owner thread before migration. Coordinate shutdown with the render loop:
unbind, destroy surface and context, terminate the display, release thread state
with `eglReleaseThread`, and release all bridge-owned native window references.
Retaining an `ANativeWindow` reference does not keep a destroyed Android surface
usable for presentation.

## PGW native bridge mapping

In Pojav-Glow-Worm, `app/src/main/jni/ctxbridges/vkgl_bridge.c` implements this
lifecycle with `vkgl_bridge.h` and `common.h`. It also uses the launcher's
`environ/environ.h` state and `pojav/log.h` logging. These callbacks are native
launcher interfaces, not exported VKGL symbols:

| Callback | Responsibility |
| --- | --- |
| `vkgl_init` | Load the DSO, resolve EGL and choose the window config |
| `vkgl_init_context` | Create one context; reject shared/secondary contexts |
| `vkgl_setup_window` / `vkgl_release_window` | Queue a retained native window or its removal |
| `vkgl_make_current` / `vkgl_get_current` | Bind/unbind or query the rendering thread's context |
| `vkgl_swap_buffers` | Consume pending window changes and present |
| `vkgl_swap_interval` | Select the supported FIFO interval |
| `vkgl_terminate` | Release EGL objects and retained native windows |

Register the callbacks in `ctxbridges/bridge_tbl.h`, add `RENDERER_VKGL` in
`renderer_config.h`, and compile the C bridge in the native `Android.mk`.
Route native initialization, context binding, swap, window release and shutdown
to this bridge in `pojav/egl_bridge.c`.

The native loader consumes these environment variables:

| Variable | Value |
| --- | --- |
| `POJAV_RENDERER` | `vkgl` |
| `POJAV_VKGL_LIB` | Absolute installed path of `libVKGL32.so` |
| `POJAVEXEC_EGL` | Absolute installed path of `libVKGL32_EGL.so` |

PGW's `glxshim/glxshim.cpp` exposes `glXGetProcAddress` and
`glXGetProcAddressARB` through the selected EGL shim for LWJGL. The SDL shim's
GL lookup loads `POJAV_VKGL_LIB` and calls `vkglGetProcAddress` directly.

## C++ runtime isolation

The default build uses `c++_shared`; bundle its matching `libc++_shared.so`.
PGW instead embeds a static C++ runtime to coexist with its other native libraries.
Its `scripts/update-vkgl.ps1` builds VKGL with `APP_STL=c++_static`,
`-Wl,--exclude-libs,ALL` and this linker version script:

```text
{
    global:
        vkglGetProcAddress*;
        EGLInterface*;
        gl*;
        egl*;
    local:
        *;
};
```

The script uses separate `obj/pojav` and `libs/pojav` directories, checks for
unwanted shared C++ dependencies and exported C++ runtime symbols, then copies
the two renderer libraries into PGW's ARM64 `jniLibs`. Rebuild and copy the pair
together whenever the native VKGL implementation changes.
