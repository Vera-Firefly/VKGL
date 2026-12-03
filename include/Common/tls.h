#ifndef COMMON_GET_SET_TLS_H
#define COMMON_GET_SET_TLS_H
// Library-owned TLS; never overwrite Android EGL's private Bionic slots.
namespace VKGL { extern thread_local void* current_gl_context; }
static inline void setGlThreadSpecific(void* ptr) { VKGL::current_gl_context = ptr; }
static inline void* getGlThreadSpecific() { return VKGL::current_gl_context; }
#endif
