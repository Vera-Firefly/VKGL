LOCAL_PATH := $(call my-dir)
VKGL_ROOT := $(LOCAL_PATH)

# Collect sources with make, independently of the host shell.
vkgl_sources = $(foreach dir,$(1),$(wildcard $(dir)/*.cpp) $(call vkgl_sources,$(wildcard $(dir)/*/)))

include $(CLEAR_VARS)
LOCAL_MODULE := VKGL32
LOCAL_C_INCLUDES := $(VKGL_ROOT)/include $(VKGL_ROOT)/deps \
    $(VKGL_ROOT)/deps/Anvil/include $(VKGL_ROOT)/deps/Anvil/deps/glslang \
    $(VKGL_ROOT)/deps/Anvil/deps/glslang/include $(VKGL_ROOT)/include/Khronos
LOCAL_SRC_FILES := $(patsubst $(VKGL_ROOT)/%,%,$(call vkgl_sources,$(VKGL_ROOT)/src/OpenGL $(VKGL_ROOT)/src/Common))
LOCAL_CPPFLAGS := -std=c++17 -frtti -fno-exceptions -fvisibility=hidden \
    -DVK_USE_PLATFORM_ANDROID_KHR -DGL_GLEXT_PROTOTYPES
ifeq ($(VKGL_TRACE),1)
LOCAL_CPPFLAGS += -DVKGL_ANDROID_TRACE
endif
LOCAL_LDLIBS := -ldl -landroid -llog
LOCAL_LDFLAGS := -Wl,-Bsymbolic-functions
LOCAL_STATIC_LIBRARIES := Anvil OSDependent OGLCompiler HLSL glslang SPIRV enkiTS
include $(BUILD_SHARED_LIBRARY)

include $(CLEAR_VARS)
LOCAL_MODULE := VKGL32_EGL
LOCAL_C_INCLUDES := $(VKGL_ROOT)/include $(VKGL_ROOT)/include/Khronos
LOCAL_SRC_FILES := $(patsubst $(VKGL_ROOT)/%,%,$(call vkgl_sources,$(VKGL_ROOT)/src/EGL))
LOCAL_CPPFLAGS := -std=c++17 -fvisibility=hidden
LOCAL_SHARED_LIBRARIES := VKGL32
include $(BUILD_SHARED_LIBRARY)

include $(VKGL_ROOT)/deps/Anvil/Android.mk
include $(VKGL_ROOT)/deps/enkiTS/Android.mk
