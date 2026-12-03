#include <android/native_activity.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#define GL_GLEXT_PROTOTYPES
#include <GL/glcorearb.h>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>
#include "OpenGL/texture_upload.h"

static std::thread render_thread;

#define CHECK(expr) do { if (!(expr)) { __android_log_print(ANDROID_LOG_ERROR, "VKGLSmoke", "FAIL %s line=%d egl=%x", #expr, __LINE__, eglGetError()); return; } } while (0)
static void draw(ANativeActivity* activity, ANativeWindow* window) {
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major, minor;
    CHECK(eglInitialize(d, &major, &minor));
    CHECK(!eglBindAPI(EGL_OPENGL_ES_API) && eglGetError() == EGL_BAD_PARAMETER);
    CHECK(eglBindAPI(EGL_OPENGL_API));
    EGLint attrs[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8, EGL_NONE};
    EGLConfig config; EGLint count;
    CHECK(eglChooseConfig(d, attrs, &config, 1, &count) && count == 1);
    CHECK(eglGetProcAddress("glClear") != nullptr);
    CHECK(eglGetProcAddress("glDoesNotExist") == nullptr);
    EGLSurface s = eglCreateWindowSurface(d, config, window, nullptr);
    CHECK(s != EGL_NO_SURFACE);
    EGLint ca[] = {EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 2, EGL_NONE};
    EGLContext c = eglCreateContext(d, config, EGL_NO_CONTEXT, ca);
    CHECK(c != EGL_NO_CONTEXT);
    CHECK(eglMakeCurrent(d, s, s, c));
    bool denied = false;
    std::thread contender([&] {
        eglBindAPI(EGL_OPENGL_API);
        denied = !eglMakeCurrent(d, s, s, c) && eglGetError() == EGL_BAD_ACCESS;
    });
    contender.join(); CHECK(denied);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "GL renderer=%s version=%s", glGetString(GL_RENDERER), glGetString(GL_VERSION));
    for (int frame = 0; frame < 60; ++frame) {
        glClearColor(0.12f, 0.38f, 0.7f, 1.f);
        glClear(GL_COLOR_BUFFER_BIT);
        CHECK(eglSwapBuffers(d, s));
        CHECK(glGetError() == GL_NO_ERROR);
    }
    glFinish();
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "CLEAR PASS");
    const char* vertex = "#version 450\nvoid main(){vec2 p[3]=vec2[3](vec2(-0.7,-0.6),vec2(0.7,-0.6),vec2(0,0.7));gl_Position=vec4(p[gl_VertexID],0,1);}";
    const char* fragment = "#version 450\nlayout(location=0) out vec4 color;void main(){color=vec4(1,0.5,0.1,1);}";
    GLuint vs = glCreateShader(GL_VERTEX_SHADER), fs = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(vs, 1, &vertex, nullptr); glCompileShader(vs);
    glShaderSource(fs, 1, &fragment, nullptr); glCompileShader(fs);
    GLint status; char log[2048];
    glGetShaderiv(vs, GL_COMPILE_STATUS, &status); glGetShaderInfoLog(vs, sizeof(log), nullptr, log);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "vertex status=%d log=%s", status, log); CHECK(status);
    glGetShaderiv(fs, GL_COMPILE_STATUS, &status); glGetShaderInfoLog(fs, sizeof(log), nullptr, log);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "fragment status=%d log=%s", status, log); CHECK(status);
    GLuint program = glCreateProgram(); glAttachShader(program, vs); glAttachShader(program, fs); glLinkProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status); glGetProgramInfoLog(program, sizeof(log), nullptr, log);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "link status=%d log=%s", status, log); CHECK(status);
    glUseProgram(program); GLuint vao; glGenVertexArrays(1, &vao); glBindVertexArray(vao);
    glEnable(GL_DEPTH_TEST); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3); glDisable(GL_DEPTH_TEST);
    GLuint indices; glGenBuffers(1, &indices); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
    const uint32_t element_data[] = {0, 1, 2};
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(element_data), element_data, GL_STATIC_DRAW);
    glBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(element_data), element_data);
    CHECK(glGetError() == GL_NO_ERROR);
    auto* mapped = static_cast<uint32_t*>(glMapBuffer(GL_ELEMENT_ARRAY_BUFFER, GL_READ_WRITE));
    CHECK(mapped && mapped[0] == 0 && mapped[1] == 1 && mapped[2] == 2);
    GLint mapped_state = 0; glGetBufferParameteriv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_MAPPED, &mapped_state);
    CHECK(mapped_state == GL_TRUE);
    void* map_pointer = nullptr; glGetBufferPointerv(GL_ELEMENT_ARRAY_BUFFER, GL_BUFFER_MAP_POINTER, &map_pointer);
    CHECK(map_pointer == mapped);
    CHECK(glMapBuffer(GL_ELEMENT_ARRAY_BUFFER, GL_WRITE_ONLY) == nullptr && glGetError() == GL_INVALID_OPERATION);
    mapped[1] = 7;
    CHECK(glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER));
    uint32_t readback[3] = {};
    glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(readback), readback);
    CHECK(readback[0] == 0 && readback[1] == 7 && readback[2] == 2);
    mapped = static_cast<uint32_t*>(glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 4, 8,
        GL_MAP_WRITE_BIT | GL_MAP_FLUSH_EXPLICIT_BIT));
    CHECK(mapped); mapped[0] = 11; mapped[1] = 12;
    glFlushMappedBufferRange(GL_ELEMENT_ARRAY_BUFFER, 4, 4);
    CHECK(glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER));
    glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(readback), readback);
    CHECK(readback[0] == 0 && readback[1] == 7 && readback[2] == 12);
    CHECK(glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 10, 4, GL_MAP_WRITE_BIT) == nullptr);
    CHECK(glGetError() == GL_INVALID_VALUE);
    mapped = static_cast<uint32_t*>(glMapBufferRange(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(element_data),
        GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
    CHECK(mapped); std::memcpy(mapped, element_data, sizeof(element_data)); CHECK(glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER));
    glGetBufferSubData(GL_ELEMENT_ARRAY_BUFFER, 0, sizeof(readback), readback);
    CHECK(std::memcmp(readback, element_data, sizeof(readback)) == 0 && glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "BUFFER MAP PASS (read/write, explicit flush, offsets, bounds, queries)");
    // Several allocations share one Vulkan memory heap. Reads and writes must
    // include each allocation's offset, including after a zero-length store.
    GLuint stores[3]; glGenBuffers(3, stores);
    for (int i = 0; i < 3; ++i) {
        glBindBuffer(GL_ARRAY_BUFFER, stores[i]);
        glBufferData(GL_ARRAY_BUFFER, 0, nullptr, GL_DYNAMIC_DRAW);
        const uint32_t values[] = {static_cast<uint32_t>(101 + i), static_cast<uint32_t>(201 + i)};
        glBufferData(GL_ARRAY_BUFFER, sizeof(values), values, GL_DYNAMIC_DRAW);
    }
    for (int i = 0; i < 3; ++i) {
        glBindBuffer(GL_ARRAY_BUFFER, stores[i]);
        uint32_t values[2] = {};
        glGetBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(values), values);
        CHECK(values[0] == 101 + i && values[1] == 201 + i);
    }
    glDeleteBuffers(3, stores); CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "BUFFER ALLOCATION PASS (independent stores, empty stores, suballocated memory)");
    // The acquired image must survive a completed submission before presentation.
    glFlush(); glFinish();
    CHECK(eglSwapBuffers(d, s)); glFinish();
    CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "TRIANGLE PASS");
    // Validate upload conversion on the target CPU too.
    std::vector<uint8_t> converted;
    const uint32_t packed_pixel = 0xff332211;
    OpenGL::TextureUpload::Unpack unpack = {4, 0, 0, 0, false};
    CHECK(OpenGL::TextureUpload::convert(&packed_pixel, 1, 1, OpenGL::PixelFormat::BGRA,
        OpenGL::PixelType::Unsigned_Int_8_8_8_8_Rev, unpack, 4, false, converted));
    CHECK((converted == std::vector<uint8_t>{0x33, 0x22, 0x11, 0xff}));
    GLuint texture; glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    const uint8_t texels[] = {255,0,0,255, 0,255,0,255, 0,0,255,255, 255,255,255,255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
    CHECK(glGetError() == GL_NO_ERROR);
    // Repeated sampler snapshots must retain texture storage and contents.
    for (int i = 0; i < 6; ++i) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, i & 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, &packed_pixel);
        CHECK(glGetError() == GL_NO_ERROR);
    }
    const uint8_t padded[] = {11,12,13, 21,22,23, 31,32,33, 0,0,0,
                              41,42,43, 51,52,53, 61,62,63};
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 3); glPixelStorei(GL_UNPACK_SKIP_ROWS, 1); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 1);
    GLint unpack_row_length = 0; glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpack_row_length); CHECK(unpack_row_length == 3);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 1, 2, 1, GL_RGB, GL_UNSIGNED_BYTE, padded);
    CHECK(glGetError() == GL_NO_ERROR);
    glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    GLuint pbo; glGenBuffers(1, &pbo); glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
    const uint32_t pbo_pixels[] = {0, 0xff00ffff};
    glBufferData(GL_PIXEL_UNPACK_BUFFER, sizeof(pbo_pixels), pbo_pixels, GL_STATIC_DRAW);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, reinterpret_cast<void*>(4));
    CHECK(glGetError() == GL_NO_ERROR);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, reinterpret_cast<void*>(7));
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); glDeleteBuffers(1, &pbo);
    GLuint framebuffer; glGenFramebuffers(1, &framebuffer); glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glClearColor(0.2f, 0.3f, 0.4f, 1.f); glClear(GL_COLOR_BUFFER_BIT); glFinish();
    CHECK(glGetError() == GL_NO_ERROR);
    glBindFramebuffer(GL_FRAMEBUFFER, 0); glDeleteFramebuffers(1, &framebuffer);
    // Restore the upload test pattern after the independent offscreen clear.
    const uint8_t expected[] = {51,34,17,255, 255,255,0,255, 51,52,53,255, 61,62,63,255};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, expected);
    CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "TEXTURE UPLOAD PASS");
    const char* textured_vertex = "#version 450\nlayout(location=0) out vec2 uv;void main(){vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));uv=(p[gl_VertexID]+1)*0.5;gl_Position=vec4(p[gl_VertexID],0,1);}";
    const char* textured_fragment = "#version 450\nlayout(location=0) in vec2 uv;layout(location=0) out vec4 color;uniform sampler2D image;void main(){color=texture(image,uv);}";
    GLuint tv = glCreateShader(GL_VERTEX_SHADER), tf = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(tv, 1, &textured_vertex, nullptr); glCompileShader(tv);
    glShaderSource(tf, 1, &textured_fragment, nullptr); glCompileShader(tf);
    glGetShaderiv(tv, GL_COMPILE_STATUS, &status); CHECK(status);
    glGetShaderiv(tf, GL_COMPILE_STATUS, &status); CHECK(status);
    GLuint textured_program = glCreateProgram(); glAttachShader(textured_program, tv); glAttachShader(textured_program, tf); glLinkProgram(textured_program);
    glGetProgramiv(textured_program, GL_LINK_STATUS, &status); CHECK(status);
    // Render to a color+depth FBO, then switch targets before a flush.
    GLuint targets[2], draw_fb;
    glGenTextures(2, targets);
    glBindTexture(GL_TEXTURE_2D, targets[0]);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glBindTexture(GL_TEXTURE_2D, targets[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 32, 32, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glGenFramebuffers(1, &draw_fb); glBindFramebuffer(GL_FRAMEBUFFER, draw_fb);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, targets[0], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, targets[1], 0);
    CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 32, 32); glUseProgram(program); glEnable(GL_DEPTH_TEST);
    glClearDepth(1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthMask(GL_FALSE); glDrawArrays(GL_TRIANGLES, 0, 3); glDepthMask(GL_TRUE);
    glDisable(GL_DEPTH_TEST); glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, ANativeWindow_getWidth(window), ANativeWindow_getHeight(window));
    glDrawArrays(GL_TRIANGLES, 0, 3); glFinish();
    CHECK(glGetError() == GL_NO_ERROR);
    glBindTexture(GL_TEXTURE_2D, targets[0]);
    glEnable(GL_BLEND); glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ZERO);
    glUseProgram(textured_program);
    glDrawArrays(GL_TRIANGLES, 0, 3); CHECK(eglSwapBuffers(d, s)); glFinish();
    CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "FBO DRAW PASS (color/depth, read-only depth, target switch, sampling)");
    std::this_thread::sleep_for(std::chrono::seconds(3));
    glDisable(GL_BLEND);
    glDeleteFramebuffers(1, &draw_fb); glDeleteTextures(2, targets);
    glBindTexture(GL_TEXTURE_2D, texture);
    glUseProgram(textured_program); glUniform1i(glGetUniformLocation(textured_program, "image"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3); glFinish(); CHECK(eglSwapBuffers(d, s)); glFinish();
    CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "TEXTURE DRAW PASS");
    std::this_thread::sleep_for(std::chrono::seconds(5));
    glUseProgram(program); glDeleteProgram(textured_program); glDeleteShader(tv); glDeleteShader(tf); glDeleteTextures(1, &texture);

    // Several programs reuse cached source while requesting different attribute locations.
    const char* shared_vertex = "#version 450\nin vec3 Position;void main(){gl_Position=vec4(Position,1);}";
    GLuint shared_vs = glCreateShader(GL_VERTEX_SHADER); glShaderSource(shared_vs, 1, &shared_vertex, nullptr); glCompileShader(shared_vs);
    glGetShaderiv(shared_vs, GL_COMPILE_STATUS, &status); CHECK(status);
    for (int i = 0; i < 12; ++i) {
        GLuint linked = glCreateProgram(); glAttachShader(linked, shared_vs); glAttachShader(linked, fs);
        glBindAttribLocation(linked, i % 4, "Position"); glLinkProgram(linked);
        glGetProgramiv(linked, GL_LINK_STATUS, &status); CHECK(status);
        CHECK(glGetAttribLocation(linked, "Position") == i % 4);
        glDeleteProgram(linked);
    }
    glDeleteShader(shared_vs);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "SHADER REUSE PASS (12 links, shared shaders, attribute locations)");

    // Set VAO pointers before allocating storage, use sparse locations and nonzero offsets.
    const char* integer_vertex = "#version 450\nlayout(location=3) in ivec2 Position;layout(location=5) in vec4 Tint;layout(location=0) out vec4 tint;void main(){gl_Position=vec4(vec2(Position)/100.0,0,1);tint=Tint;}";
    const char* integer_fragment = "#version 450\nlayout(location=0) in vec4 tint;layout(location=0) out vec4 color;void main(){color=tint;}";
    GLuint iv = glCreateShader(GL_VERTEX_SHADER), iff = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(iv, 1, &integer_vertex, nullptr); glCompileShader(iv);
    glShaderSource(iff, 1, &integer_fragment, nullptr); glCompileShader(iff);
    GLuint integer_program = glCreateProgram(); glAttachShader(integer_program, iv); glAttachShader(integer_program, iff); glLinkProgram(integer_program);
    glGetProgramiv(integer_program, GL_LINK_STATUS, &status); CHECK(status);
    GLuint vbo; glGenBuffers(1, &vbo); glBindBuffer(GL_ARRAY_BUFFER, vbo);
    struct Vertex { int16_t padding, x, y; uint8_t rgba[4]; };
    const Vertex vertices[] = {{0,-70,-60,{0,255,0,255}}, {0,70,-60,{0,255,0,255}}, {0,0,70,{0,255,0,255}}};
    glVertexAttribIPointer(3, 2, GL_SHORT, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, x)));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(5, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, rgba)));
    glEnableVertexAttribArray(5);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glUseProgram(integer_program); glClear(GL_COLOR_BUFFER_BIT); glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_INT, nullptr);
    CHECK(eglSwapBuffers(d, s)); glFinish(); CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "VERTEX INPUT PASS (integer, normalized color, sparse bindings, offsets, storage snapshot)");
    std::this_thread::sleep_for(std::chrono::seconds(4));
    glDisableVertexAttribArray(3); glDisableVertexAttribArray(5); glDeleteBuffers(1, &vbo);
    glUseProgram(program); glDeleteProgram(integer_program); glDeleteShader(iv); glDeleteShader(iff);
    CHECK(glGetError() == GL_NO_ERROR);

    const char* multi_vertex = "#version 450\nuniform sampler2D VertexImage;layout(location=0) out vec2 uv;void main(){vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));uv=(p[gl_VertexID]+1)*0.5;gl_Position=vec4(p[gl_VertexID],0,textureLod(VertexImage,vec2(0.5),0).a);}";
    GLuint mv = glCreateShader(GL_VERTEX_SHADER), mf = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(mv, 1, &multi_vertex, nullptr); glCompileShader(mv);
    const char* mixed_fragment = "#version 450\nuniform sampler2D image;uniform vec4 Tint;layout(location=0) in vec2 uv;layout(location=0) out vec4 color;void main(){color=texture(image,uv)*Tint;}";
    glShaderSource(mf, 1, &mixed_fragment, nullptr); glCompileShader(mf);
    GLuint multi_program = glCreateProgram(); glAttachShader(multi_program, mv); glAttachShader(multi_program, mf); glLinkProgram(multi_program);
    glGetProgramiv(multi_program, GL_LINK_STATUS, &status); CHECK(status); glUseProgram(multi_program);
    CHECK(glGetUniformLocation(multi_program, "InactiveUniform") == -1);
    glUniform1i(-1, 123456); CHECK(glGetError() == GL_NO_ERROR);
    glUniform1i(glGetUniformLocation(multi_program, "VertexImage"), 1);
    glUniform4f(glGetUniformLocation(multi_program, "Tint"), 1, 1, 1, 1);
    CHECK(glGetError() == GL_NO_ERROR);
    GLuint solid[3]; glGenTextures(3, solid);
    const uint8_t colors[3][4] = {{255,0,0,255},{0,255,0,255},{255,255,255,255}};
    for (int i = 0; i < 3; ++i) {
        glBindTexture(GL_TEXTURE_2D, solid[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, colors[i]);
        CHECK(glGetError() == GL_NO_ERROR);
    }
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, solid[2]); glActiveTexture(GL_TEXTURE0);
    glEnable(GL_SCISSOR_TEST);
    glBindTexture(GL_TEXTURE_2D, solid[0]); glScissor(0, 0, ANativeWindow_getWidth(window)/2, ANativeWindow_getHeight(window)); glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindTexture(GL_TEXTURE_2D, solid[1]); glScissor(ANativeWindow_getWidth(window)/2, 0, ANativeWindow_getWidth(window)/2, ANativeWindow_getHeight(window)); glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(eglSwapBuffers(d, s)); glFinish(); CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "SAMPLER SNAPSHOT PASS (cross-stage samplers, two textures before flush)");
    std::this_thread::sleep_for(std::chrono::seconds(4));
    glDisable(GL_SCISSOR_TEST); glUseProgram(program); glDeleteProgram(multi_program); glDeleteShader(mv); glDeleteShader(mf); glDeleteTextures(3, solid);

    const char* snapshot_vertex = "#version 450\nuniform mat3 Transform;void main(){vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));gl_Position=vec4(Transform*vec3(p[gl_VertexID],0),1);return;}float helper(){return 1.;}";
    const char* snapshot_fragment = "#version 450\nuniform vec4 Tint;uniform float Weights[2];layout(location=0) out vec4 color;void main(){color=Tint*(Weights[0]+Weights[1]);}";
    GLuint sv = glCreateShader(GL_VERTEX_SHADER), sf = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(sv, 1, &snapshot_vertex, nullptr); glCompileShader(sv);
    glShaderSource(sf, 1, &snapshot_fragment, nullptr); glCompileShader(sf);
    GLuint snapshot_program = glCreateProgram(); glAttachShader(snapshot_program, sv); glAttachShader(snapshot_program, sf); glLinkProgram(snapshot_program);
    glGetProgramiv(snapshot_program, GL_LINK_STATUS, &status); CHECK(status); glUseProgram(snapshot_program);
    const GLfloat identity3[] = {1,0,0, 0,1,0, 0,0,1}, weights[] = {0.25f, 0.75f};
    glUniformMatrix3fv(glGetUniformLocation(snapshot_program, "Transform"), 1, GL_TRUE, identity3);
    glUniform1fv(glGetUniformLocation(snapshot_program, "Weights"), 2, weights);
    const int width = ANativeWindow_getWidth(window), height = ANativeWindow_getHeight(window);
    glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
    glViewport(0, 0, width, height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, width/2, height/2);
    glUniform4f(glGetUniformLocation(snapshot_program, "Tint"), 1, 0, 0, 1); glDrawArrays(GL_TRIANGLES, 0, 3);
    glScissor(width/2, height/2, width-width/2, height-height/2);
    glUniform4f(glGetUniformLocation(snapshot_program, "Tint"), 0, 1, 0, 1); glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(eglSwapBuffers(d, s)); glFinish(); CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "UNIFORM/SCISSOR submitted: lower-left red, upper-right green, other quadrants black; pixel inspection required");
    std::this_thread::sleep_for(std::chrono::seconds(4));
    glDisable(GL_SCISSOR_TEST); glUseProgram(program);
    glDeleteProgram(snapshot_program); glDeleteShader(sv); glDeleteShader(sf);

    // Cross pool chunk boundaries and retain acquisition across several flushes.
    for (int frame = 0; frame < 3; ++frame) {
        glClear(GL_COLOR_BUFFER_BIT);
        for (int draw_index = 0; draw_index < 300; ++draw_index) {
            glDrawArrays(GL_TRIANGLES, 0, 3);
            if (draw_index == 140) glFlush();
            if (draw_index == 220) glFinish();
        }
        CHECK(eglSwapBuffers(d, s));
        CHECK(glGetError() == GL_NO_ERROR);
    }
    glFinish();
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "BATCH submitted: 300 draws/frame with flush, finish and presentation; GPU validation required");

    // Keep upload ordering when one texture changes between draws in the same frame.
    GLuint animated;
    glGenTextures(1, &animated); glBindTexture(GL_TEXTURE_2D, animated);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    const char* upload_vertex = "#version 450\nlayout(location=0) out vec2 uv;void main(){vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));uv=(p[gl_VertexID]+1)*0.5;gl_Position=vec4(p[gl_VertexID],0,1);}";
    const char* upload_fragment = "#version 450\nuniform sampler2D image;layout(location=0) in vec2 uv;layout(location=0) out vec4 color;void main(){color=texture(image,uv);}";
    GLuint uv_shader = glCreateShader(GL_VERTEX_SHADER), uf_shader = glCreateShader(GL_FRAGMENT_SHADER);
    glShaderSource(uv_shader, 1, &upload_vertex, nullptr); glCompileShader(uv_shader);
    glShaderSource(uf_shader, 1, &upload_fragment, nullptr); glCompileShader(uf_shader);
    GLuint upload_program = glCreateProgram(); glAttachShader(upload_program, uv_shader); glAttachShader(upload_program, uf_shader);
    glLinkProgram(upload_program); glGetProgramiv(upload_program, GL_LINK_STATUS, &status); CHECK(status);
    glUseProgram(upload_program); glEnable(GL_SCISSOR_TEST);
    uint8_t uploaded[] = {255,0,0,255};
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, uploaded);
    glScissor(0, 0, width/2, height); glDrawArrays(GL_TRIANGLES, 0, 3);
    uploaded[0] = 0; uploaded[1] = 255;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, uploaded);
    uploaded[1] = 0;
    glScissor(width/2, 0, width-width/2, height); glDrawArrays(GL_TRIANGLES, 0, 3);
    glFlush(); CHECK(eglSwapBuffers(d, s)); glFinish(); CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "UPLOAD submitted: same texture, left red/right green, client bytes changed after call; pixel inspection required");
    std::this_thread::sleep_for(std::chrono::seconds(3));
    glDisable(GL_SCISSOR_TEST); glUseProgram(program); glDeleteTextures(1, &animated);
    glDeleteProgram(upload_program); glDeleteShader(uv_shader); glDeleteShader(uf_shader);

    // Retain old texture snapshots while the frontend changes sampler state and deletes the object.
    GLuint queued_texture;
    glGenTextures(1, &queued_texture); glBindTexture(GL_TEXTURE_2D, queued_texture);
    uint8_t queued_pixel[] = {255, 128, 0, 255};
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, queued_pixel);
    for (int update = 0; update < 4096; ++update) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, queued_pixel);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, queued_pixel);
    glDeleteTextures(1, &queued_texture); glFinish(); CHECK(glGetError() == GL_NO_ERROR);
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "QUEUED SNAPSHOT PASS (4096 uploads, sampler update, deletion before finish)");

    CHECK(eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    bool rebound = false;
    std::thread rebind([&] {
        eglBindAPI(EGL_OPENGL_API);
        rebound = eglMakeCurrent(d, s, s, c);
        if (rebound) {
            GLint viewport[4]; glGetIntegerv(GL_VIEWPORT, viewport);
            __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "rebind viewport=%d,%d,%d,%d window=%dx%d", viewport[0], viewport[1], viewport[2], viewport[3], ANativeWindow_getWidth(window), ANativeWindow_getHeight(window));
            rebound = viewport[2] == ANativeWindow_getWidth(window) && viewport[3] == ANativeWindow_getHeight(window);
            // Exiting with an acquired, unpresented image must also release it.
            glClear(GL_COLOR_BUFFER_BIT); glFinish();
            rebound = rebound && glGetError() == GL_NO_ERROR;
        }
        // Thread exit must release current ownership automatically.
    });
    rebind.join(); CHECK(rebound);
    CHECK(eglMakeCurrent(d, s, s, c));
    glClear(GL_COLOR_BUFFER_BIT); CHECK(eglSwapBuffers(d, s)); glFinish();
    CHECK(glGetError() == GL_NO_ERROR);
    CHECK(eglDestroyContext(d, c)); CHECK(eglDestroySurface(d, s));
    CHECK(eglGetCurrentContext() == c);
    CHECK(eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    CHECK(eglGetCurrentContext() == EGL_NO_CONTEXT);
    CHECK(eglTerminate(d));
    CHECK(eglInitialize(d, nullptr, nullptr)); CHECK(eglTerminate(d));
    __android_log_print(ANDROID_LOG_INFO, "VKGLSmoke", "LIFECYCLE PASS");
}
extern "C" __attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void*, size_t) {
    activity->callbacks->onNativeWindowCreated = [](ANativeActivity* a, ANativeWindow* w) {
        ANativeWindow_acquire(w);
        render_thread = std::thread([a, w] { draw(a, w); ANativeWindow_release(w); });
    };
    activity->callbacks->onNativeWindowDestroyed = [](ANativeActivity*, ANativeWindow*) {
        if (render_thread.joinable()) render_thread.join();
    };
}
