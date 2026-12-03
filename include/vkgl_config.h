//#define VKGL_DUMP_API_CALLS
//#define VKGL_INCLUDE_GDI32
#define VKGL_INCLUDE_OPENGL
//#define VKGL_INCLUDE_WGL

//#define _WIN32

#define _DEBUG
// debug

#if !defined(__ANDROID__) || defined(VKGL_ANDROID_TRACE)
#define FUNC_DEBUG_GLAPI_CALL
// FUN_ENTRY_GLAPI_CALL();

#define FUNC_DEBUG
// FUN_ENTRY();

#endif

#define ERROR_TRACE
// vkgl_assert(); vkgl_assert_fail(); vkgl_not_implement();

#if !defined(__ANDROID__) || defined(VKGL_ANDROID_TRACE)
#define MSG_PRINTF
#endif
// vkgl_printf();

