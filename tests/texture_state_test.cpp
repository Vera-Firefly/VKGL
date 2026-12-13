#include "OpenGL/frontend/gl_texture_manager.h"
#include "OpenGL/frontend/gl_buffer_manager.h"
#include "OpenGL/frontend/gl_framebuffer_manager.h"
#include "OpenGL/frontend/gl_renderbuffer_manager.h"
#include "OpenGL/frontend/gl_state_manager.h"
#include "OpenGL/frontend/gl_vao_manager.h"
#include "OpenGL/texture_target.h"
#include "OpenGL/converters.h"
#include "OpenGL/frontend/gl_formats.h"
#include "OpenGL/utils_enum.h"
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
    uint32_t get_max_combined_texture_image_units() const override { return 48; }
    uint32_t get_max_combined_vertex_uniform_components() const override { return 16; }
    uint32_t get_max_combined_uniform_blocks() const override { return 16; }
    uint32_t get_max_cube_map_texture_size() const override { return 16; }
    uint32_t get_max_depth_texture_samples() const override { return 16; }
    uint32_t get_max_draw_buffers() const override { return 8; }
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

class Surface final : public VKGL::IWSIContext {
    uint32_t version = 3, zero = 0;
    int interval = 1;
    bool disabled = false;
    VKGL::PixelFormatRequirements format{};
public:
    const uint32_t& get_major_version() const override { return version; }
    const uint32_t& get_minor_version() const override { return zero; }
    const uint32_t& get_n_layer_plane() const override { return zero; }
    void get_rendering_surface_size(uint32_t* width, uint32_t* height) const override { *width = *height = 64; }
    const VKGL::PixelFormatRequirements& get_pixel_format_requirements() const override { return format; }
    const int& get_swap_interval() const override { return interval; }
    const bool& is_debug_context() const override { return disabled; }
    const bool& is_forward_compatible_context() const override { return disabled; }
};

class Managers final : public OpenGL::IContextObjectManagers {
public:
    OpenGL::GLBufferManagerUniquePtr buffers = OpenGL::GLBufferManager::create();
    OpenGL::GLFramebufferManagerUniquePtr framebuffers;
    OpenGL::GLRenderbufferManagerUniquePtr renderbuffers = OpenGL::GLRenderbufferManager::create();
    OpenGL::GLVAOManagerUniquePtr vaos;
    OpenGL::GLTextureManager* textures = nullptr;
    OpenGL::GLBufferManager* get_buffer_manager_ptr() const override { return buffers.get(); }
    OpenGL::GLFramebufferManager* get_framebuffer_manager_ptr() const override { return framebuffers.get(); }
    OpenGL::GLLimits* get_limits_ptr() const override { return nullptr; }
    OpenGL::GLProgramManager* get_program_manager_ptr() const override { return nullptr; }
    OpenGL::GLRenderbufferManager* get_renderbuffer_manager_ptr() const override { return renderbuffers.get(); }
    OpenGL::GLShaderManager* get_shader_manager_ptr() const override { return nullptr; }
    OpenGL::GLStateManager* get_state_manager_ptr() const override { return nullptr; }
    OpenGL::GLTextureManager* get_texture_manager_ptr() const override { return textures; }
    OpenGL::GLVAOManager* get_vao_manager_ptr() const override { return vaos.get(); }
    OpenGL::GLCompatibilityManager* get_compatibility_manager_ptr() const override { return nullptr; }
};

int main() {
    {
        Limits limits;
        Surface surface;
        Managers managers;
        managers.framebuffers = OpenGL::GLFramebufferManager::create(&limits, &surface, &managers);
        auto fb_textures = OpenGL::GLTextureManager::create(&limits);
        managers.textures = fb_textures.get();
        GLuint fb = 0, texture = 0;
        managers.framebuffers->generate_ids(1, &fb);
        fb_textures->generate_ids(1, &texture);
        assert(managers.framebuffers->mark_id_as_alive(fb));
        assert(fb_textures->mark_id_as_alive(texture));
        fb_textures->on_texture_bound_to_target(texture, OpenGL::TextureTarget::_2D);
        for (auto attachment : {OpenGL::FramebufferAttachmentPoint::Color_Attachment0,
                                OpenGL::FramebufferAttachmentPoint::Depth_Stencil_Attachment}) {
            assert(managers.framebuffers->set_attachment_texture_2D(fb, attachment, OpenGL::TextureTarget::_2D,
                fb_textures->acquire_current_latest_snapshot_reference(texture), 0));
            auto snapshot = managers.framebuffers->acquire_current_latest_snapshot_reference(fb);
            const auto& marker = snapshot->get_payload().time_marker;
            const auto* old_fb = managers.framebuffers->get_framebuffer_state(fb, &marker);
            assert(managers.framebuffers->set_attachment_texture_2D(fb, attachment, OpenGL::TextureTarget::_2D,
                fb_textures->acquire_current_latest_snapshot_reference(0), 0));
            const auto* detached = managers.framebuffers->get_framebuffer_state(fb, nullptr);
            if (attachment == OpenGL::FramebufferAttachmentPoint::Color_Attachment0) {
                assert(old_fb->color_attachments[0].texture_reference_ptr->get_payload().id == texture);
                assert(detached->color_attachments[0].type == OpenGL::FramebufferAttachmentObjectType::None);
                assert(!detached->color_attachments[0].texture_reference_ptr);
            } else {
                assert(old_fb->depth_attachment.texture_reference_ptr->get_payload().id == texture);
                assert(old_fb->stencil_attachment.texture_reference_ptr->get_payload().id == texture);
                assert(detached->depth_attachment.type == OpenGL::FramebufferAttachmentObjectType::None);
                assert(detached->stencil_attachment.type == OpenGL::FramebufferAttachmentObjectType::None);
                assert(!detached->depth_attachment.texture_reference_ptr && !detached->stencil_attachment.texture_reference_ptr);
            }
        }
        managers.framebuffers->delete_ids(1, &fb);
        managers.vaos = OpenGL::GLVAOManager::create(&limits, &managers);
        OpenGL::GLStateManager state(&limits, &managers, &surface);
        assert(state.get_state()->texture_image_units.size() == 48);
        for (uint32_t unit : {0u, 15u, 16u, 31u, 47u}) {
            state.set_active_texture(unit);
            state.set_texture_binding(unit, OpenGL::TextureTarget::_2D, unit + 100);
            assert(state.get_state()->active_texture_unit == unit);
            assert(state.get_state()->texture_image_units.at(unit).binding_2d == unit + 100);
            assert(state.get_error() == OpenGL::ErrorCode::No_Error);
        }
        for (uint32_t unit : {48u, UINT32_MAX}) {
            state.set_active_texture(unit);
            assert(state.get_error() == OpenGL::ErrorCode::Invalid_Enum);
            assert(state.get_state()->active_texture_unit == 47);
            state.set_texture_binding(unit, OpenGL::TextureTarget::_2D, 999);
            assert(state.get_error() == OpenGL::ErrorCode::Invalid_Value);
            assert(state.get_state()->texture_image_units.at(47).binding_2d == 147);
        }
        GLuint buffer = 0;
        managers.buffers->generate_ids(1, &buffer);
        assert(managers.buffers->mark_id_as_alive(buffer));
        assert(managers.buffers->set_buffer_store_size(buffer, 64));
        state.set_bound_buffer_object(OpenGL::BufferTarget::Array_Buffer,
            managers.buffers->acquire_always_latest_snapshot_reference(buffer));
        state.set_bound_buffer_object(OpenGL::BufferTarget::Pixel_Pack_Buffer,
            managers.buffers->acquire_always_latest_snapshot_reference(buffer));
        state.set_bound_buffer_object(OpenGL::BufferTarget::Uniform_Buffer, 0,
            managers.buffers->acquire_always_latest_snapshot_reference(buffer), 16, 32);
        auto draw = state.acquire_draw_snapshot_reference();
        auto full = state.acquire_current_latest_snapshot_reference();
        const auto* draw_state = state.get_state(draw->get_payload().time_marker);
        const auto* full_state = state.get_state(full->get_payload().time_marker);
        assert(draw_state->draw_framebuffer_proxy_reference_ptr);
        assert(draw_state->vao_proxy_reference_ptr);
        assert(!draw_state->read_framebuffer_proxy_reference_ptr && !draw_state->renderbuffer_proxy_reference_ptr);
        for (const auto& binding : draw_state->nonindexed_buffer_proxy_binding_ptrs) assert(!binding);
        assert(full_state->read_framebuffer_proxy_reference_ptr && full_state->renderbuffer_proxy_reference_ptr);
        const auto& pack = full_state->nonindexed_buffer_proxy_binding_ptrs[static_cast<size_t>(OpenGL::BufferTarget::Pixel_Pack_Buffer)];
        assert(pack && pack->get_payload().id == buffer);
        const auto& uniform = draw_state->indexed_buffer_proxy_binding_ptrs.at(
            OpenGL::IndexedBufferTarget(OpenGL::BufferTarget::Uniform_Buffer, 0));
        assert(uniform.start_offset == 16 && uniform.size == 32);
        const auto& old = uniform.reference_ptr->get_payload();
        assert(managers.buffers->get_buffer_size(old.id, &old.time_marker) == 64);
        assert(managers.buffers->set_buffer_store_size(buffer, 128));
        auto next_draw = state.acquire_draw_snapshot_reference();
        const auto* next_state = state.get_state(next_draw->get_payload().time_marker);
        const auto& updated = next_state->indexed_buffer_proxy_binding_ptrs.at(
            OpenGL::IndexedBufferTarget(OpenGL::BufferTarget::Uniform_Buffer, 0)).reference_ptr->get_payload();
        assert(updated.time_marker != old.time_marker);
        assert(managers.buffers->get_buffer_size(updated.id, &updated.time_marker) == 128);
        assert(managers.buffers->get_buffer_size(old.id, &old.time_marker) == 64);
        assert(managers.buffers->get_buffer_size(pack->get_payload().id, &pack->get_payload().time_marker) == 64);
        managers.buffers->delete_ids(1, &buffer);
    }
    {
        const auto format = OpenGL::Utils::get_internal_format_for_gl_enum(GL_RGB16);
        assert(format == OpenGL::InternalFormat::RGB16);
        assert(OpenGL::Utils::get_gl_enum_for_internal_format(format) == GL_RGB16);
        assert(OpenGL::GLFormats::is_sized_internal_format(format));
        assert(OpenGL::GLFormats::get_format_data_type_for_non_base_internal_format(format) == OpenGL::FormatDataType::UNorm);
        uint32_t rgba[4] = {}, ds[2] = {}, shared = 0;
        assert(OpenGL::GLFormats::get_per_component_bit_size_for_sized_internal_format(format, rgba, ds, &shared));
        assert(rgba[0] == 16 && rgba[1] == 16 && rgba[2] == 16 && rgba[3] == 0);
        assert(ds[0] == 0 && ds[1] == 0 && shared == 0);
    }
    {
        const uint64_t values[] = {0, 64, 256, INT32_MAX, uint64_t(INT32_MAX) + 1, UINT64_MAX};
        const int32_t signed_expected[] = {0, 64, 256, INT32_MAX, INT32_MAX, INT32_MAX};
        const uint32_t unsigned_expected[] = {0, 64, 256, uint32_t(INT32_MAX), uint32_t(INT32_MAX) + 1, UINT32_MAX};
        int32_t signed_values[6] = {};
        uint32_t unsigned_values[6] = {};
        OpenGL::Converters::convert(OpenGL::GetSetArgumentType::Unsigned_Int64, values, 6,
            OpenGL::GetSetArgumentType::Int, signed_values);
        OpenGL::Converters::convert(OpenGL::GetSetArgumentType::Unsigned_Int64, values, 6,
            OpenGL::GetSetArgumentType::Unsigned_Int, unsigned_values);
        for (size_t i = 0; i < 6; ++i) {
            assert(signed_values[i] == signed_expected[i]);
            assert(unsigned_values[i] == unsigned_expected[i]);
        }
    }
    Limits limits;
    auto textures = OpenGL::GLTextureManager::create(&limits);
    {
        using namespace OpenGL;
        GLuint samplers[2] = {};
        assert(textures->generate_samplers(-1, samplers) == ErrorCode::Invalid_Value);
        assert(textures->generate_samplers(2, samplers) == ErrorCode::No_Error);
        assert(samplers[0] && samplers[1] && samplers[0] != samplers[1]);
        assert(textures->is_sampler(samplers[0]) && !textures->is_sampler(0));
        assert(textures->bind_sampler(48, samplers[0]) == ErrorCode::Invalid_Value);
        assert(textures->bind_sampler(0, UINT32_MAX) == ErrorCode::Invalid_Operation);
        assert(textures->bind_sampler(0, samplers[0]) == ErrorCode::No_Error);
        assert(textures->bind_sampler(1, samplers[1]) == ErrorCode::No_Error);
        auto old = textures->capture_sampler(0);
        assert(old && old->mag_filter == TextureMagFilter::Linear);
        GLint nearest = GL_NEAREST;
        assert(textures->sampler_parameter(samplers[0], GL_TEXTURE_MAG_FILTER,
            GetSetArgumentType::Int, &nearest, true) == ErrorCode::No_Error);
        auto current = textures->capture_sampler(0);
        assert(current->mag_filter == TextureMagFilter::Nearest);
        assert(old->mag_filter == TextureMagFilter::Linear);
        assert(textures->sampler_parameter(samplers[0], GL_TEXTURE_MAG_FILTER,
            GetSetArgumentType::Int, &nearest, true) == ErrorCode::No_Error);
        assert(textures->capture_sampler(0) == current);
        assert(textures->capture_sampler(1)->mag_filter == TextureMagFilter::Linear);
        GLint invalid = GL_REPEAT;
        assert(textures->sampler_parameter(samplers[0], GL_TEXTURE_MAG_FILTER,
            GetSetArgumentType::Int, &invalid, true) == ErrorCode::Invalid_Enum);
        assert(textures->capture_sampler(0) == current);
        GLfloat max_lod = 0.0f;
        assert(textures->sampler_parameter(samplers[0], GL_TEXTURE_MAX_LOD,
            GetSetArgumentType::Float, &max_lod, true) == ErrorCode::No_Error);
        auto lod_state = textures->capture_sampler(0);
        assert(textures->sampler_parameter(samplers[0], GL_TEXTURE_MAX_LOD,
            GetSetArgumentType::Float, &max_lod, true) == ErrorCode::No_Error);
        assert(textures->capture_sampler(0) == lod_state);
        GLint queried = -1;
        assert(textures->sampler_parameter(samplers[0], GL_TEXTURE_MAX_LOD,
            GetSetArgumentType::Int, &queried, false) == ErrorCode::No_Error && queried == 0);
        assert(textures->delete_samplers(1, samplers) == ErrorCode::No_Error);
        assert(!textures->capture_sampler(0) && textures->get_bound_sampler(0) == 0);
        assert(!textures->is_sampler(samplers[0]));
        assert(current->mag_filter == TextureMagFilter::Nearest);
        assert(textures->bind_sampler(1, 0) == ErrorCode::No_Error && !textures->capture_sampler(1));
        assert(textures->delete_samplers(2, samplers) == ErrorCode::No_Error);
    }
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
    textures->set_texture_mip_properties(id, 4, OpenGL::InternalFormat::RGBA8, 1, 1, 1, 0, 1, false);
    set(OpenGL::TextureProperty::Texture_Max_Level, 3);
    auto max_changed = reference();
    set(OpenGL::TextureProperty::Texture_Max_Level, 3);
    auto max_repeat = reference();
    assert(max_repeat->get_payload().time_marker == max_changed->get_payload().time_marker);
    const std::vector<OpenGL::TextureMipStateUniquePtr>* mips = nullptr;
    assert(textures->get_texture_mip_state_ptr(id, &max_changed->get_payload().time_marker, nullptr, &mips));
    assert(mips && mips->size() > 4 && mips->at(4)->width == 1);
    textures->set_texture_mip_properties(id, 5, OpenGL::InternalFormat::RGBA8, 0, 0, 1, 0, 1, false);
    assert(textures->get_texture_mip_state_ptr(id, nullptr, nullptr, &mips));
    assert(mips->at(5)->width == 0 && mips->at(5)->height == 0);

    GLuint cube;
    assert(textures->generate_ids(1, &cube) && textures->mark_id_as_alive(cube));
    textures->on_texture_bound_to_target(cube, OpenGL::TextureTarget::Cube_Map);
    for (uint32_t face = 0; face < 6; ++face)
        textures->set_texture_mip_properties(cube, 0, OpenGL::InternalFormat::RGBA8, 16, 16, 1, 0, 1, false, face);
    auto cube_snapshot = textures->acquire_current_latest_snapshot_reference(cube);
    textures->set_texture_mip_properties(cube, 0, OpenGL::InternalFormat::RGBA8, 8, 8, 1, 0, 1, false, 2);
    for (uint32_t face = 0; face < 6; ++face) {
        uint32_t layers = 0;
        assert(textures->get_texture_mip_state_ptr(cube, nullptr, &layers, &mips, face));
        assert(layers == 6 && mips->at(0)->width == (face == 2 ? 8 : 16));
        assert(textures->get_texture_mip_state_ptr(cube, &cube_snapshot->get_payload().time_marker, nullptr, &mips, face));
        assert(mips->at(0)->width == 16);
    }
    assert(OpenGL::cube_face_layer(OpenGL::TextureTarget::Cube_Map_Positive_X) == 0);
    assert(OpenGL::cube_face_layer(OpenGL::TextureTarget::Cube_Map_Negative_Z) == 5);
    assert(OpenGL::texture_binding_target(OpenGL::TextureTarget::Cube_Map_Positive_Y) == OpenGL::TextureTarget::Cube_Map);
    assert(OpenGL::texture_binding_target(OpenGL::TextureTarget::_2D) == OpenGL::TextureTarget::_2D);

    {
        std::vector<OpenGL::UniformResource> resources(7);
        for (auto& resource : resources) {
            resource.binding = UINT32_MAX;
            resource.is_sampler = false;
        }
        resources[0].binding = 2;
        resources[0].buffer_blocks.resize(2);
        resources[0].buffer_blocks[0].snapshot = std::make_shared<OpenGL::UniformBufferSnapshot>();
        resources[0].buffer_blocks[0].snapshot->bytes = {1, 2, 3};
        resources[0].buffer_blocks[1].snapshot = std::make_shared<OpenGL::UniformBufferSnapshot>();
        resources[0].buffer_blocks[1].snapshot->bytes = {4, 5};
        resources[1].binding = 5;
        resources[1].is_sampler = true;
        resources[1].samplers.resize(2);
        resources[1].samplers[0].texture_unit = 3;
        resources[1].samplers[1].texture_unit = 1;
        resources[2].is_sampler = true;
        resources[2].samplers.resize(1);
        resources[2].samplers[0].texture_unit = 99;
        resources[3].binding = 7;
        resources[3].buffer_blocks.resize(1);
        resources[3].buffer_blocks[0].snapshot = resources[0].buffer_blocks[0].snapshot;
        resources[4].binding = 8;
        resources[4].is_sampler = true;
        resources[4].samplers.resize(1);
        resources[4].samplers[0].target = OpenGL::TextureTarget::Cube_Map;
        resources[4].samplers[0].texture_unit = 2;
        resources[5].binding = 9;
        resources[6].binding = 10;
        resources[6].is_sampler = true;

        const OpenGL::GLPayload payload(0, {}, {});
        std::weak_ptr<OpenGL::UniformBufferSnapshot> retained = resources[0].buffer_blocks[0].snapshot;
        OpenGL::GLContextStateBindingReferences draw(payload, payload);
        std::vector<uint32_t> units, bindings;
        std::vector<OpenGL::TextureTarget> targets;
        auto capture = [&](OpenGL::TextureUnit unit, uint32_t binding, OpenGL::TextureTarget target) {
            targets.push_back(target);
            units.push_back(unit);
            bindings.push_back(binding);
            return textures->acquire_shared_latest_snapshot_reference(id);
        };
        assert(draw.capture_uniform_resources(resources, capture));
        assert((targets == std::vector<OpenGL::TextureTarget>{OpenGL::TextureTarget::_2D, OpenGL::TextureTarget::_2D, OpenGL::TextureTarget::Cube_Map}));
        assert((units == std::vector<uint32_t>{3, 1, 2}));
        assert((bindings == std::vector<uint32_t>{5, 5, 8}));
        assert(draw.sampled_textures.size() == 3 && draw.uniform_snapshots.size() == 3);
        assert(draw.sampled_textures[0] == draw.sampled_textures[1]);
        assert(draw.sampled_textures[0] == draw.sampled_textures[2]);
        const size_t offsets[] = {0, 0, 0, 2, 2, 3, 3};
        const size_t counts[] = {2, 2, 0, 1, 1, 0, 0};
        for (size_t i = 0; i < resources.size(); ++i) {
            assert(draw.uniform_resource_ranges[i].offset == offsets[i]);
            assert(draw.uniform_resource_ranges[i].count == counts[i]);
        }
        const auto texture_marker = draw.sampled_textures[0]->get_payload().time_marker;
        set(OpenGL::TextureProperty::Texture_Mag_Filter, GL_LINEAR);
        assert(textures->get_texture_state_ptr(id, &texture_marker, &old_state));
        assert(old_state->mag_filter == OpenGL::TextureMagFilter::Nearest);
        resources[0].buffer_blocks[0].snapshot = std::make_shared<OpenGL::UniformBufferSnapshot>();
        assert((draw.uniform_snapshots[0]->bytes == std::vector<uint8_t>{1, 2, 3}));
        assert(draw.uniform_snapshots[0] == draw.uniform_snapshots[2]);
        resources.clear();
        assert(!retained.expired());
        assert(draw.capture_uniform_resources(resources, capture));
        assert(retained.expired());
        assert(draw.sampled_textures.empty() && draw.uniform_snapshots.empty() && draw.uniform_resource_ranges.empty());

        resources.resize(1);
        resources[0].binding = 0;
        resources[0].is_sampler = true;
        resources[0].samplers.resize(2);
        size_t attempts = 0;
        assert(!draw.capture_uniform_resources(resources, [&](OpenGL::TextureUnit, uint32_t, OpenGL::TextureTarget) -> OpenGL::GLTextureReferenceUniquePtr {
            ++attempts;
            return attempts == 1 ? reference() : nullptr;
        }));
        assert(attempts == 2 && draw.sampled_textures.size() == 1);
    }
}
