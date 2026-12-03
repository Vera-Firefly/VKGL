// Android window EGL implementation. Unsupported facilities fail explicitly.
#define EGLAPI extern __attribute__((visibility("default")))
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <android/native_window.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include "Common/types.h"
#include "OpenGL/entrypoints/egl_Interface.h"

namespace {
struct Surface {
    ANativeWindow* window;
    bool deleted = false;
    std::thread::id owner;
    explicit Surface(ANativeWindow* w) : window(w) { ANativeWindow_acquire(w); }
    ~Surface() { ANativeWindow_release(window); }
};
struct Context final : VKGL::IWSIContext {
    uint32_t major = 3, minor = 2, plane = 0;
    bool debug = false, forward = false, deleted = false, initialized = false;
    int interval = 1;
    VKGL::PixelFormatRequirements pixels{8, 8, 24, 8, 8, 8};
    std::shared_ptr<Surface> surface;
    std::thread::id owner;
    void* backend = nullptr;
    void* gl = nullptr;
    ~Context() {
        if (gl) EGLInterface.p_destroy_gl_context(gl);
        if (backend) EGLInterface.p_destroy_vk_backend(backend);
    }
    const uint32_t& get_major_version() const override { return major; }
    const uint32_t& get_minor_version() const override { return minor; }
    const uint32_t& get_n_layer_plane() const override { return plane; }
    void get_rendering_surface_size(uint32_t* w, uint32_t* h) const override {
        *w = surface ? ANativeWindow_getWidth(surface->window) : 1;
        *h = surface ? ANativeWindow_getHeight(surface->window) : 1;
    }
    const VKGL::PixelFormatRequirements& get_pixel_format_requirements() const override { return pixels; }
    const int& get_swap_interval() const override { return interval; }
    const bool& is_debug_context() const override { return debug; }
    const bool& is_forward_compatible_context() const override { return forward; }
};
struct State {
    std::mutex mutex;
    bool initialized = false;
    int config = 1;
    std::unordered_map<EGLContext, std::shared_ptr<Context>> contexts;
    std::unordered_map<EGLSurface, std::shared_ptr<Surface>> surfaces;
};
State& state() { static State* s = new State; return *s; }
EGLDisplay display() { return reinterpret_cast<EGLDisplay>(&state()); }
EGLConfig config() { return reinterpret_cast<EGLConfig>(&state().config); }
thread_local EGLint error = EGL_SUCCESS;
thread_local EGLenum api = EGL_OPENGL_ES_API;
struct Binding {
    std::shared_ptr<Context> ctx;
    EGLSurface draw = EGL_NO_SURFACE;
    ~Binding();
};
thread_local Binding binding;
EGLBoolean fail(EGLint code) { error = code; return EGL_FALSE; }
bool valid(EGLDisplay d) {
    if (d != display()) { fail(EGL_BAD_DISPLAY); return false; }
    if (!state().initialized) { fail(EGL_NOT_INITIALIZED); return false; }
    return true;
}
void unbind() {
    if (!binding.ctx) return;
    auto ctx = binding.ctx;
    if (ctx->gl) EGLInterface.p_finish(ctx->gl);
    EGLInterface.p_make_current(nullptr);
    if (ctx->surface) {
        EGLInterface.p_destroy_vk_surface_swapchain(ctx->backend, ctx->surface->window);
        ctx->surface->owner = {};
        ctx->surface.reset();
    }
    ctx->owner = {};
    binding.ctx.reset();
    binding.draw = EGL_NO_SURFACE;
}
Binding::~Binding() {
    std::lock_guard<std::mutex> lock(state().mutex);
    unbind();
}
EGLint config_value(EGLint attr, bool& known) {
    known = true;
    switch (attr) {
        case EGL_CONFIG_ID: return 1;
        case EGL_RED_SIZE: case EGL_GREEN_SIZE: case EGL_BLUE_SIZE: case EGL_ALPHA_SIZE: return 8;
        case EGL_BUFFER_SIZE: return 32;
        case EGL_DEPTH_SIZE: return 24;
        case EGL_STENCIL_SIZE: return 8;
        case EGL_SAMPLES: case EGL_SAMPLE_BUFFERS:
        case EGL_LEVEL: case EGL_LUMINANCE_SIZE: case EGL_ALPHA_MASK_SIZE: case EGL_CONFORMANT: return 0;
        case EGL_SURFACE_TYPE: return EGL_WINDOW_BIT;
        case EGL_RENDERABLE_TYPE: return EGL_OPENGL_BIT;
        case EGL_COLOR_BUFFER_TYPE: return EGL_RGB_BUFFER;
        case EGL_CONFIG_CAVEAT: case EGL_TRANSPARENT_TYPE: return EGL_NONE;
        case EGL_NATIVE_VISUAL_ID: return WINDOW_FORMAT_RGBA_8888;
        case EGL_NATIVE_VISUAL_TYPE: return 0;
        case EGL_NATIVE_RENDERABLE: case EGL_BIND_TO_TEXTURE_RGB: case EGL_BIND_TO_TEXTURE_RGBA: return EGL_FALSE;
        case EGL_MIN_SWAP_INTERVAL: return 1;
        case EGL_MAX_SWAP_INTERVAL: return 1;
        default: known = false; return 0;
    }
}
}
namespace VKGLEGL {
EGLint eglGetError() { EGLint e = error; error = EGL_SUCCESS; return e; }
EGLDisplay eglGetDisplay(EGLNativeDisplayType native) {
    if (native != EGL_DEFAULT_DISPLAY) { fail(EGL_BAD_PARAMETER); return EGL_NO_DISPLAY; }
    return display();
}
EGLBoolean eglInitialize(EGLDisplay d, EGLint* major, EGLint* minor) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (d != display()) return fail(EGL_BAD_DISPLAY);
    state().initialized = true;
    if (major) *major = 1;
    if (minor) *minor = 4;
    return EGL_TRUE;
}
EGLBoolean eglGetConfigs(EGLDisplay d, EGLConfig* configs, EGLint size, EGLint* count) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    if (!count || size < 0) return fail(EGL_BAD_PARAMETER);
    *count = configs ? (size > 0 ? 1 : 0) : 1;
    if (configs && size > 0) configs[0] = config();
    return EGL_TRUE;
}
EGLBoolean eglGetConfigAttrib(EGLDisplay d, EGLConfig c, EGLint attr, EGLint* value) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    if (c != config()) return fail(EGL_BAD_CONFIG);
    if (!value) return fail(EGL_BAD_PARAMETER);
    bool known; EGLint v = config_value(attr, known);
    if (!known) return fail(EGL_BAD_ATTRIBUTE);
    *value = v; return EGL_TRUE;
}
EGLBoolean eglChooseConfig(EGLDisplay d, const EGLint* attrs, EGLConfig* configs, EGLint size, EGLint* count) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    if (!count || size < 0) return fail(EGL_BAD_PARAMETER);
    bool match = true;
    // EGL defaults to ES1, which this desktop OpenGL backend does not implement.
    EGLint renderable = EGL_OPENGL_ES_BIT;
    for (auto p = attrs; p && *p != EGL_NONE; p += 2) {
        bool known; EGLint v = config_value(p[0], known);
        if (!known) return fail(EGL_BAD_ATTRIBUTE);
        if (p[0] == EGL_RENDERABLE_TYPE) renderable = p[1];
        if (p[1] == EGL_DONT_CARE) continue;
        if (p[0] == EGL_SURFACE_TYPE || p[0] == EGL_RENDERABLE_TYPE || p[0] == EGL_CONFORMANT) match &= (v & p[1]) == p[1];
        else if (p[0] == EGL_CONFIG_ID || p[0] == EGL_COLOR_BUFFER_TYPE || p[0] == EGL_LEVEL || p[0] == EGL_CONFIG_CAVEAT || p[0] == EGL_TRANSPARENT_TYPE) match &= v == p[1];
        else match &= v >= p[1];
    }
    match &= renderable == EGL_DONT_CARE || renderable == EGL_OPENGL_BIT;
    *count = match ? (configs ? (size > 0 ? 1 : 0) : 1) : 0;
    if (match && configs && size > 0) configs[0] = config();
    return EGL_TRUE;
}
EGLBoolean eglBindAPI(EGLenum requested) {
    if (requested != EGL_OPENGL_API) return fail(EGL_BAD_PARAMETER);
    api = requested; return EGL_TRUE;
}
EGLenum eglQueryAPI() { return api; }
EGLSurface eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType window, const EGLint* attrs) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_NO_SURFACE;
    if (c != config()) { fail(EGL_BAD_CONFIG); return EGL_NO_SURFACE; }
    if (!window) { fail(EGL_BAD_NATIVE_WINDOW); return EGL_NO_SURFACE; }
    for (auto p = attrs; p && *p != EGL_NONE; p += 2)
        if (p[0] != EGL_RENDER_BUFFER || p[1] != EGL_BACK_BUFFER) { fail(EGL_BAD_ATTRIBUTE); return EGL_NO_SURFACE; }
    for (auto& item : state().surfaces)
        if (item.second->window == window) { fail(EGL_BAD_ALLOC); return EGL_NO_SURFACE; }
    auto s = std::make_shared<Surface>(window);
    auto handle = reinterpret_cast<EGLSurface>(s.get());
    state().surfaces.emplace(handle, s); return handle;
}
EGLContext eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext share, const EGLint* attrs) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_NO_CONTEXT;
    if (c != config()) { fail(EGL_BAD_CONFIG); return EGL_NO_CONTEXT; }
    if (api != EGL_OPENGL_API || share != EGL_NO_CONTEXT) { fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; }
    auto ctx = std::make_shared<Context>();
    for (auto p = attrs; p && *p != EGL_NONE; p += 2) {
        switch (p[0]) {
            case EGL_CONTEXT_MAJOR_VERSION_KHR: if (p[1] < 1 || p[1] > 3) { fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; } ctx->major = p[1]; break;
            case EGL_CONTEXT_MINOR_VERSION_KHR: if (p[1] < 0 || p[1] > 2) { fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; } ctx->minor = p[1]; break;
            case EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR: if (p[1] != EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR) { fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; } break;
            case EGL_CONTEXT_FLAGS_KHR:
                if (p[1] & ~EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE_BIT_KHR) { fail(EGL_BAD_MATCH); return EGL_NO_CONTEXT; }
                ctx->forward = p[1] != 0; break;
            default: fail(EGL_BAD_ATTRIBUTE); return EGL_NO_CONTEXT;
        }
    }
    auto handle = reinterpret_cast<EGLContext>(ctx.get());
    state().contexts.emplace(handle, ctx); return handle;
}
EGLBoolean eglMakeCurrent(EGLDisplay d, EGLSurface draw, EGLSurface read, EGLContext handle) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    if (handle == EGL_NO_CONTEXT) {
        if (draw != EGL_NO_SURFACE || read != EGL_NO_SURFACE) return fail(EGL_BAD_MATCH);
        unbind(); return EGL_TRUE;
    }
    auto ci = state().contexts.find(handle);
    if (ci == state().contexts.end() || ci->second->deleted) return fail(EGL_BAD_CONTEXT);
    auto si = state().surfaces.find(draw);
    if (si == state().surfaces.end() || si->second->deleted) return fail(EGL_BAD_SURFACE);
    if (draw != read) return fail(EGL_BAD_MATCH);
    auto ctx = ci->second; auto surface = si->second;
    auto self = std::this_thread::get_id();
    if ((ctx->owner != std::thread::id{} && ctx->owner != self) ||
        (surface->owner != std::thread::id{} && surface->owner != self)) return fail(EGL_BAD_ACCESS);
    if (binding.ctx == ctx && binding.draw == draw) return EGL_TRUE;
    unbind();
    ctx->surface = surface;
    if (!ctx->backend) ctx->backend = EGLInterface.p_create_vk_backend(ctx.get());
    if (!ctx->backend) { ctx->surface.reset(); return fail(EGL_NOT_INITIALIZED); }
    if (!ctx->gl) {
        ctx->gl = EGLInterface.p_create_gl_context(ctx.get(), ctx->backend);
        if (!ctx->gl) { ctx->surface.reset(); return fail(EGL_BAD_ALLOC); }
        EGLInterface.p_set_vk_backend_gl_context(ctx->gl, ctx->backend);
    }
    if (!EGLInterface.p_create_vk_surface_swapchain(ctx->backend, surface->window)) {
        EGLInterface.p_destroy_vk_surface_swapchain(ctx->backend, surface->window);
        ctx->surface.reset(); return fail(EGL_BAD_NATIVE_WINDOW);
    }
    ctx->owner = surface->owner = self;
    binding.ctx = ctx; binding.draw = draw;
    EGLInterface.p_make_current(ctx->gl);
    if (!ctx->initialized) {
        using Viewport = void (*)(int, int, int, int);
        reinterpret_cast<Viewport>(vkglGetProcAddress("glViewport"))(0, 0, ANativeWindow_getWidth(surface->window), ANativeWindow_getHeight(surface->window));
        ctx->initialized = true;
    }
    return EGL_TRUE;
}
EGLBoolean eglDestroyContext(EGLDisplay d, EGLContext handle) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    auto i = state().contexts.find(handle);
    if (i == state().contexts.end()) return fail(EGL_BAD_CONTEXT);
    i->second->deleted = true; state().contexts.erase(i); return EGL_TRUE;
}
EGLBoolean eglDestroySurface(EGLDisplay d, EGLSurface handle) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    auto i = state().surfaces.find(handle);
    if (i == state().surfaces.end()) return fail(EGL_BAD_SURFACE);
    i->second->deleted = true; state().surfaces.erase(i); return EGL_TRUE;
}
EGLBoolean eglSwapBuffers(EGLDisplay d, EGLSurface handle) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    if (!binding.ctx || binding.draw != handle) return fail(EGL_BAD_SURFACE);
    EGLInterface.p_swap_buffers(binding.ctx->gl); return EGL_TRUE;
}
EGLBoolean eglSwapInterval(EGLDisplay d, EGLint interval) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    if (!binding.ctx) return fail(EGL_BAD_CONTEXT);
    // The current backend uses FIFO presentation.
    binding.ctx->interval = 1; return EGL_TRUE;
}
EGLContext eglGetCurrentContext() { return binding.ctx ? reinterpret_cast<EGLContext>(binding.ctx.get()) : EGL_NO_CONTEXT; }
EGLDisplay eglGetCurrentDisplay() { return binding.ctx ? display() : EGL_NO_DISPLAY; }
EGLSurface eglGetCurrentSurface(EGLint which) {
    if (which != EGL_DRAW && which != EGL_READ) { fail(EGL_BAD_PARAMETER); return EGL_NO_SURFACE; }
    return binding.draw;
}
EGLBoolean eglQuerySurface(EGLDisplay d, EGLSurface handle, EGLint attr, EGLint* value) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    auto i = state().surfaces.find(handle);
    if (i == state().surfaces.end()) return fail(EGL_BAD_SURFACE);
    if (!value) return fail(EGL_BAD_PARAMETER);
    switch (attr) {
        case EGL_WIDTH: *value = ANativeWindow_getWidth(i->second->window); break;
        case EGL_HEIGHT: *value = ANativeWindow_getHeight(i->second->window); break;
        case EGL_CONFIG_ID: *value = 1; break;
        case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; break;
        case EGL_SWAP_BEHAVIOR: *value = EGL_BUFFER_DESTROYED; break;
        default: return fail(EGL_BAD_ATTRIBUTE);
    }
    return EGL_TRUE;
}
EGLBoolean eglQueryContext(EGLDisplay d, EGLContext handle, EGLint attr, EGLint* value) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return EGL_FALSE;
    auto i = state().contexts.find(handle);
    if (i == state().contexts.end()) return fail(EGL_BAD_CONTEXT);
    if (!value) return fail(EGL_BAD_PARAMETER);
    switch (attr) {
        case EGL_CONFIG_ID: *value = 1; break;
        case EGL_CONTEXT_CLIENT_TYPE: *value = EGL_OPENGL_API; break;
        case EGL_CONTEXT_CLIENT_VERSION: *value = i->second->major; break;
        case EGL_RENDER_BUFFER: *value = EGL_BACK_BUFFER; break;
        default: return fail(EGL_BAD_ATTRIBUTE);
    }
    return EGL_TRUE;
}
const char* eglQueryString(EGLDisplay d, EGLint name) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (!valid(d)) return nullptr;
    switch (name) {
        case EGL_VENDOR: return "VKGL";
        case EGL_VERSION: return "1.4 VKGL experimental";
        case EGL_CLIENT_APIS: return "OpenGL";
        case EGL_EXTENSIONS: return "EGL_KHR_create_context";
        default: fail(EGL_BAD_PARAMETER); return nullptr;
    }
}
EGLBoolean eglReleaseThread() {
    std::lock_guard<std::mutex> lock(state().mutex);
    unbind(); api = EGL_OPENGL_ES_API; error = EGL_SUCCESS; return EGL_TRUE;
}
EGLBoolean eglTerminate(EGLDisplay d) {
    std::lock_guard<std::mutex> lock(state().mutex);
    if (d != display()) return fail(EGL_BAD_DISPLAY);
    unbind(); state().contexts.clear(); state().surfaces.clear(); state().initialized = false; return EGL_TRUE;
}
EGLBoolean eglWaitClient() { if (binding.ctx) EGLInterface.p_finish(binding.ctx->gl); return EGL_TRUE; }
EGLBoolean eglWaitGL() { return eglWaitClient(); }
EGLBoolean eglWaitNative(EGLint engine) { return engine == EGL_CORE_NATIVE_ENGINE ? EGL_TRUE : fail(EGL_BAD_PARAMETER); }
EGLSurface eglCreatePbufferSurface(EGLDisplay d, EGLConfig, const EGLint*) { fail(valid(d) ? EGL_BAD_MATCH : error); return EGL_NO_SURFACE; }
EGLSurface eglCreatePixmapSurface(EGLDisplay d, EGLConfig, EGLNativePixmapType, const EGLint*) { fail(valid(d) ? EGL_BAD_MATCH : error); return EGL_NO_SURFACE; }
EGLBoolean eglCopyBuffers(EGLDisplay, EGLSurface, EGLNativePixmapType) { return fail(EGL_BAD_MATCH); }
EGLBoolean eglBindTexImage(EGLDisplay, EGLSurface, EGLint) { return fail(EGL_BAD_MATCH); }
EGLBoolean eglReleaseTexImage(EGLDisplay, EGLSurface, EGLint) { return fail(EGL_BAD_MATCH); }
EGLBoolean eglSurfaceAttrib(EGLDisplay, EGLSurface, EGLint, EGLint) { return fail(EGL_BAD_ATTRIBUTE); }
__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char* name);
}
#include "egl_dispatch.inc"
