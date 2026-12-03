#include "OpenGL/entrypoints/egl_Interface.h"
#include <cstring>
#include <dlfcn.h>
extern "C" void* vkglEglGetProcAddress(const char* name);
extern "C" void* vkglGetProcAddress(const char* name) {
    if (!name) return nullptr;
    if (void* egl = vkglEglGetProcAddress(name)) return egl;
    if (std::strncmp(name, "gl", 2) != 0) return nullptr;
    static void* library = dlopen("libVKGL32.so", RTLD_NOW | RTLD_LOCAL);
    return library ? dlsym(library, name) : nullptr;
}
