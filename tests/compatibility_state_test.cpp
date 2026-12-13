#include "OpenGL/frontend/gl_compatibility_manager.h"
#include "vkgl_limits.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace VKGL { namespace Debug {
void assert_failed(const char* file, unsigned int line, const char* condition) {
    std::fprintf(stderr, "%s:%u: %s\n", file, line, condition);
    std::abort();
}
}}

extern "C" void glDeleteProgram(GLuint) {}
struct Upload {
    GLuint buffer;
    const void* source;
    std::vector<unsigned char> bytes;
};
static GLuint bound_buffer;
static GLuint next_buffer = 1;
static std::vector<Upload> uploads;
static std::vector<GLuint> deleted_buffers;
static OpenGL::GLCompatibilityManager* active_manager;
static std::vector<unsigned char> drawn_vertices;
static bool immediate_draw;
static GLint element_buffer = 77;
static std::vector<GLuint> drawn_indices;
extern "C" void glDrawArrays(GLenum, GLint first, GLsizei count) {
    assert(first == 0 && count == 2);
    auto& arrays = active_manager->get_fpe_state()->vertex_arrays;
    auto& array = arrays.vertex_array;
    if (immediate_draw) {
        const auto* color = static_cast<const glm::vec4*>(arrays.color_array.pointer);
        assert(*color == glm::vec4(0.2f, 0.4f, 0.6f, 1.0f));
        return;
    }
    const auto* data = static_cast<const unsigned char*>(array.pointer);
    if (array.bound_buffer) {
        for (const auto& upload : uploads) if (upload.buffer == array.bound_buffer) data = upload.bytes.data();
    }
    drawn_vertices.assign(data, data + 24);
}
extern "C" void glGetBufferSubData(GLenum, GLintptr, GLsizeiptr, void*) { std::abort(); }
extern "C" void glGetIntegerv(GLenum target, GLint* value) {
    assert(target == GL_ELEMENT_ARRAY_BUFFER_BINDING);
    *value = element_buffer;
}
namespace OpenGL {
void vkglDeleteVertexArrays(GLsizei, const GLuint*) {}
void vkglDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void* indices, GLint base) {
    assert(mode == GL_TRIANGLES && type == GL_UNSIGNED_INT && indices == nullptr);
    const auto& bytes = uploads.back().bytes;
    drawn_indices.resize(count);
    std::memcpy(drawn_indices.data(), bytes.data(), count * sizeof(GLuint));
    for (auto& index : drawn_indices) index += base;
}
}
extern "C" void glGenBuffers(GLsizei count, GLuint* buffers) {
    while (count-- > 0) *buffers++ = next_buffer++;
}
extern "C" void glBindBuffer(GLenum target, GLuint buffer) {
    if (target == GL_ELEMENT_ARRAY_BUFFER) element_buffer = buffer;
    else { assert(target == GL_ARRAY_BUFFER); bound_buffer = buffer; }
}
extern "C" void glDeleteBuffers(GLsizei count, const GLuint* buffers) {
    deleted_buffers.insert(deleted_buffers.end(), buffers, buffers + count);
}
extern "C" void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
    assert((target == GL_ARRAY_BUFFER || target == GL_ELEMENT_ARRAY_BUFFER) && (usage == GL_DYNAMIC_DRAW || usage == GL_STATIC_DRAW));
    Upload upload{bound_buffer, data, std::vector<unsigned char>(size)};
    std::memcpy(upload.bytes.data(), data, size);
    uploads.push_back(std::move(upload));
}

int main() {
    const std::string long_name(256, 'x');
    assert(string_format("%s:%d:%g", long_name.c_str(), 17, 0.5) == long_name + ":17:0.5");
    OpenGL::GLCompatibilityManager manager(nullptr);
    auto* state = manager.get_fpe_state();
    assert(state->state.current_bound_matrix_ptr == &state->matrices.gl_ModelViewMatrix);
    assert(state->matrices.gl_TextureMatrix.size() == VKGL_MAX_TEXTURE_COORDS);
    assert(state->light.gl_LightSource.size() == VKGL_MAX_LIGHTS);
    assert(state->matrices.gl_ModelViewMatrix == glm::mat4(1.0f));
    assert(state->matrices.gl_ProjectionMatrix == glm::mat4(1.0f));
    assert(state->matrices.gl_TextureMatrix[0] == glm::mat4(1.0f));
    *state->state.current_bound_matrix_ptr = glm::mat4(1.0f);
    assert(state->matrices.gl_ModelViewMatrix == glm::mat4(1.0f));

    alignas(float) unsigned char data[256] = {};
    auto& arrays = state->vertex_arrays;
    auto set_array = [&](OpenGL::FpeState::FpeVertexArrays::FpeClientArray& array,
                         GLint size, GLenum type, GLsizei stride, size_t offset) {
        array.enabled = true;
        array.size = size;
        array.type = type;
        array.stride = stride;
        array.pointer = data + offset;
    };
    set_array(arrays.vertex_array, 3, GL_FLOAT, 24, 0);
    set_array(arrays.tex_coord_arrays[0], 2, GL_FLOAT, 24, 12);
    set_array(arrays.color_array, 4, GL_UNSIGNED_BYTE, 24, 20);
    set_array(arrays.normal_array, 3, GL_FLOAT, 0, 128);
    state->state.current_bound_buffer = 99;
    assert(manager.update_fpe_vertex_buffers(3));
    assert(uploads.size() == 2);
    assert(uploads[0].source == data && uploads[0].bytes.size() == 72);
    assert(uploads[1].source == data + 128 && uploads[1].bytes.size() == 36);
    assert(arrays.vertex_array.fpe_buffer == arrays.color_array.fpe_buffer);
    assert(arrays.vertex_array.fpe_offset == 0);
    assert(arrays.tex_coord_arrays[0].fpe_offset == 12);
    assert(arrays.color_array.fpe_offset == 20);
    assert(bound_buffer == 99);

    data[0] = 42;
    assert(manager.update_fpe_vertex_buffers(3));
    assert(uploads.size() == 4 && uploads[2].bytes[0] == 42);
    assert(arrays.vertex_array.pointer == data);
    assert(arrays.color_array.pointer == data + 20);
    assert(uploads[2].buffer == uploads[0].buffer);
    assert(deleted_buffers.empty());

    arrays.vertex_array.bound_buffer = 88;
    arrays.normal_array.enabled = false;
    assert(manager.update_fpe_vertex_buffers(3));
    assert(uploads.size() == 5);
    assert(uploads.back().source == data + 12 && uploads.back().bytes.size() == 60);
    assert(arrays.tex_coord_arrays[0].fpe_offset == 0);
    assert(arrays.color_array.fpe_offset == 8);
    assert(deleted_buffers.empty());

    set_array(arrays.vertex_array, 3, GL_FLOAT, 4, 128);
    arrays.vertex_array.bound_buffer = 0;
    assert(manager.update_fpe_vertex_buffers(1));
    assert(uploads.back().source == data + 128 && uploads.back().bytes.size() == 12);
    const auto upload_count = uploads.size();
    assert(manager.update_fpe_vertex_buffers(0));
    assert(uploads.size() == upload_count);

    const auto list = manager.allocate_lists(3);
    assert(list != 0 && !manager.is_list(list));
    assert(manager.allocate_lists(1) == list + 3);
    int value = 0;
    assert(manager.begin_list(list, GL_COMPILE));
    assert(manager.record_command([&]() { ++value; }));
    assert(value == 0 && manager.end_list() && manager.is_list(list));
    manager.call_list(list);
    manager.call_list(list);
    assert(value == 2);
    assert(manager.begin_list(list + 1, GL_COMPILE_AND_EXECUTE));
    if (!manager.record_command([&]() { value += 10; })) value += 10;
    assert(value == 12 && manager.end_list());
    manager.call_list(list + 1);
    assert(value == 22);
    manager.delete_lists(list, 3);
    assert(!manager.is_list(list));
    assert(manager.allocate_lists(3) == list);

    auto* matrix = state->state.current_bound_matrix_ptr;
    *matrix = glm::mat4(1.0f);
    manager.push_matrix();
    *matrix = glm::mat4(2.0f);
    assert(manager.pop_matrix() && *matrix == glm::mat4(1.0f));
    assert(!manager.pop_matrix());

    arrays.color_array.enabled = false;
    arrays.tex_coord_arrays[0].enabled = false;
    set_array(arrays.vertex_array, 3, GL_FLOAT, 0, 0);
    data[12] = 17;
    active_manager = &manager;
    assert(manager.begin_list(list, GL_COMPILE));
    assert(manager.record_draw_arrays(GL_TRIANGLES, 1, 2));
    assert(manager.end_list());
    data[12] = 99;
    manager.call_list(list);
    assert(drawn_vertices.size() == 24 && drawn_vertices[0] == 17);
    assert(arrays.vertex_array.pointer == data);
    const auto list_uploads = uploads.size();
    manager.call_list(list);
    assert(uploads.size() == list_uploads && drawn_vertices[0] == 17);
    manager.delete_lists(list, 1);
    assert(!deleted_buffers.empty());

    immediate_draw = true;
    state->current_color = glm::vec4(0.2f, 0.4f, 0.6f, 1.0f);
    assert(manager.begin_immediate(GL_LINES));
    assert(!manager.begin_immediate(GL_LINES));
    manager.immediate_vertex(glm::vec4(0, 0, 0, 1));
    manager.immediate_vertex(glm::vec4(1, 0, 0, 1));
    assert(manager.end_immediate() && !manager.end_immediate());
    assert(arrays.vertex_array.pointer == data);
    manager.draw_quad_arrays(4, 8);
    assert((drawn_indices == std::vector<GLuint>{4, 5, 6, 4, 6, 7, 8, 9, 10, 8, 10, 11}));
    assert(element_buffer == 77);
    const auto quad_uploads = uploads.size();
    manager.draw_quad_arrays(0, 4);
    assert(uploads.size() == quad_uploads);
    assert((drawn_indices == std::vector<GLuint>{0, 1, 2, 0, 2, 3}));
    GLdouble values[16];
    uint32_t count = 0;
    state->matrices.gl_ModelViewMatrix = glm::mat4(3.0f);
    assert(manager.get_parameter(GL_MODELVIEW_MATRIX, values, count) && count == 16);
    assert(values[0] == 3 && values[5] == 3 && values[1] == 0);
    state->state.current_active_texture_unit = 1;
    state->matrices.gl_TextureMatrix[1] = glm::mat4(4.0f);
    assert(manager.get_parameter(GL_TEXTURE_MATRIX, values, count) && count == 16 && values[0] == 4);
    assert(!manager.get_parameter(GL_VIEWPORT, values, count));
    GLfloat parameter = GL_COMBINE;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, &parameter) == GL_NO_ERROR);
    parameter = GL_INTERPOLATE;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_COMBINE_RGB, &parameter) == GL_NO_ERROR);
    parameter = GL_CONSTANT;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_SOURCE2_RGB, &parameter) == GL_NO_ERROR);
    parameter = GL_SRC_ALPHA;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_OPERAND2_RGB, &parameter) == GL_NO_ERROR);
    parameter = 2.0f;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_RGB_SCALE, &parameter) == GL_NO_ERROR);
    parameter = 3.0f;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_RGB_SCALE, &parameter) == GL_INVALID_VALUE);
    assert(manager.get_texture_env(GL_TEXTURE_ENV, GL_RGB_SCALE, &parameter) && parameter == 2.0f);
    const GLfloat env_color[] = {0.2f, 0.4f, 0.6f, 0.8f};
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, env_color) == GL_NO_ERROR);
    GLfloat result_color[4];
    assert(manager.get_texture_env(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, result_color));
    assert(std::memcmp(env_color, result_color, sizeof(env_color)) == 0);
    assert(state->texture_env.combine[0].rgb == GL_MODULATE);
    const auto code = manager.texture_combine_code(1, state->texture_env.combine[1]);
    assert(code.find("mix(combine1rgb1, combine1rgb0, combine1rgb2)") != std::string::npos);
    assert(code.find("vec3(gl_TextureEnvColor[1].a)") != std::string::npos);
    assert(code.find("* 2.0") != std::string::npos);
    parameter = GL_TEXTURE0;
    assert(manager.set_texture_env(GL_TEXTURE_ENV, GL_SOURCE0_RGB, &parameter) == GL_NO_ERROR);
    const auto crossbar = manager.texture_combine_code(1, state->texture_env.combine[1]);
    assert(crossbar.find("TexColor0.rgb") != std::string::npos);
}
