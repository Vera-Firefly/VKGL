#include "OpenGL/frontend/gl_texture_manager.h"
#include <cassert>
#include <cstdlib>
#include <cstdio>

namespace VKGL { namespace Debug {
void assert_failed(const char* file, unsigned int line, const char* condition) {
    std::fprintf(stderr, "%s:%u: %s\n", file, line, condition);
    std::abort();
}
}}
namespace OpenGL {
const TimeMarker LATEST_SNAPSHOT_AVAILABLE{};
}

class Limits final : public OpenGL::IGLLimits {
public:
    const float* get_aliased_line_width_range_vec2() const override { static const float values[2] = {}; return values; }
    const std::vector<OpenGL::InternalFormat>& get_compressed_texture_formats() const override { static const std::vector<OpenGL::InternalFormat> values; return values; }
    uint32_t get_max_3d_texture_size() const override { return 16; }
    uint32_t get_max_array_texture_layers() const override { return 16; }
    uint32_t get_max_clip_distances() const override { return 16; }
    uint32_t get_max_color_attachments() const override { return 16; }
    uint32_t get_max_color_texture_samples() const override { return 16; }
    uint32_t get_max_combined_fragment_uniform_components() const override { return 16; }
    uint32_t get_max_combined_geometry_uniform_components() const override { return 16; }
    uint32_t get_max_combined_texture_image_units() const override { return 16; }
    uint32_t get_max_combined_vertex_uniform_components() const override { return 16; }
    uint32_t get_max_combined_uniform_blocks() const override { return 16; }
    uint32_t get_max_cube_map_texture_size() const override { return 16; }
    uint32_t get_max_depth_texture_samples() const override { return 16; }
    uint32_t get_max_draw_buffers() const override { return 16; }
    uint32_t get_max_elements_indices() const override { return 16; }
    uint32_t get_max_elements_vertices() const override { return 16; }
    uint32_t get_max_fragment_input_components() const override { return 16; }
    uint32_t get_max_fragment_uniform_blocks() const override { return 16; }
    uint32_t get_max_fragment_uniform_components() const override { return 16; }
    uint32_t get_max_geometry_input_components() const override { return 16; }
    uint32_t get_max_geometry_output_components() const override { return 16; }
    uint32_t get_max_geometry_output_vertices() const override { return 16; }
    uint32_t get_max_geometry_texture_image_units() const override { return 16; }
    uint32_t get_max_geometry_total_output_components() const override { return 16; }
    uint32_t get_max_geometry_uniform_blocks() const override { return 16; }
    uint32_t get_max_geometry_uniform_components() const override { return 16; }
    uint32_t get_max_integer_samples() const override { return 16; }
    uint32_t get_max_program_texel_offset() const override { return 16; }
    uint32_t get_max_rectangle_texture_size() const override { return 16; }
    uint32_t get_max_renderbuffer_size() const override { return 16; }
    uint32_t get_max_sample_mask_words() const override { return 16; }
    uint32_t get_max_samples() const override { return 16; }
    uint32_t get_max_server_wait_timeout() const override { return 16; }
    uint32_t get_max_texture_buffer_size() const override { return 16; }
    uint32_t get_max_texture_image_units() const override { return 16; }
    float get_max_texture_lod_bias() const override { return 16; }
    uint32_t get_max_texture_size() const override { return 16; }
    uint32_t get_max_transform_feedback_buffers() const override { return 16; }
    uint32_t get_max_transform_feedback_interleaved_components() const override { return 16; }
    uint32_t get_max_transform_feedback_separate_attribs() const override { return 16; }
    uint32_t get_max_transform_feedback_separate_components() const override { return 16; }
    uint32_t get_max_uniform_block_size() const override { return 16; }
    uint32_t get_max_uniform_buffer_bindings() const override { return 16; }
    uint32_t get_max_varying_components() const override { return 16; }
    uint32_t get_max_vertex_attribs() const override { return 16; }
    uint32_t get_max_vertex_output_components() const override { return 16; }
    uint32_t get_max_vertex_texture_image_units() const override { return 16; }
    uint32_t get_max_vertex_uniform_blocks() const override { return 16; }
    uint32_t get_max_vertex_uniform_components() const override { return 16; }
    int32_t get_min_program_texel_offset() const override { return 16; }
    float get_point_size_granularity() const override { return 16; }
    const float* get_point_size_range_vec2() const override { static const float values[2] = {}; return values; }
    uint32_t get_query_counter_bits() const override { return 16; }
    float get_smooth_line_width_granularity() const override { return 16; }
    const float* get_smooth_line_width_range_vec2() const override { static const float values[2] = {}; return values; }
    uint32_t get_subpixel_bits() const override { return 16; }
    uint32_t get_uniform_buffer_offset_alignment() const override { return 16; }
};

int main() {
    Limits limits;
    auto textures = OpenGL::GLTextureManager::create(&limits);
    GLuint id;
    assert(textures && textures->generate_ids(1, &id));
    assert(textures->mark_id_as_alive(id));
    textures->on_texture_bound_to_target(id, OpenGL::TextureTarget::_2D);
    auto set = [&](OpenGL::TextureProperty property, int value) {
        textures->set_texture_parameter(id, property, OpenGL::GetSetArgumentType::Int, &value);
    };
    auto reference = [&] { return textures->acquire_current_latest_snapshot_reference(id); };
    auto initial = reference();
    set(OpenGL::TextureProperty::Texture_Mag_Filter, GL_LINEAR);
    set(OpenGL::TextureProperty::Texture_Wrap_S, GL_REPEAT);
    auto unchanged = reference();
    assert(unchanged->get_payload().time_marker == initial->get_payload().time_marker);
    set(OpenGL::TextureProperty::Texture_Mag_Filter, GL_NEAREST);
    auto changed = reference();
    assert(changed->get_payload().time_marker != initial->get_payload().time_marker);
    const OpenGL::TextureState* old_state = nullptr;
    const OpenGL::TextureState* new_state = nullptr;
    assert(textures->get_texture_state_ptr(id, &initial->get_payload().time_marker, &old_state));
    assert(textures->get_texture_state_ptr(id, &changed->get_payload().time_marker, &new_state));
    assert(old_state->mag_filter == OpenGL::TextureMagFilter::Linear);
    assert(new_state->mag_filter == OpenGL::TextureMagFilter::Nearest);
    const float nearest = GL_NEAREST;
    textures->set_texture_parameter(id, OpenGL::TextureProperty::Texture_Mag_Filter,
                                   OpenGL::GetSetArgumentType::Float, &nearest);
    auto float_repeat = reference();
    assert(float_repeat->get_payload().time_marker == changed->get_payload().time_marker);
    const float bias = 0.000001f;
    textures->set_texture_parameter(id, OpenGL::TextureProperty::Texture_Lod_Bias,
                                   OpenGL::GetSetArgumentType::Float, &bias);
    auto bias_changed = reference();
    assert(bias_changed->get_payload().time_marker != changed->get_payload().time_marker);
    set(OpenGL::TextureProperty::Texture_Max_Level, 3);
    auto max_changed = reference();
    set(OpenGL::TextureProperty::Texture_Max_Level, 3);
    auto max_repeat = reference();
    assert(max_repeat->get_payload().time_marker == max_changed->get_payload().time_marker);
    const std::vector<OpenGL::TextureMipStateUniquePtr>* mips = nullptr;
    assert(textures->get_texture_mip_state_ptr(id, &max_changed->get_payload().time_marker, nullptr, &mips));
    assert(mips && mips->size() == 4);
}
