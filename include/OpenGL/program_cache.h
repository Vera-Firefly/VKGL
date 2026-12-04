#ifndef VKGL_PROGRAM_CACHE_H
#define VKGL_PROGRAM_CACHE_H

#include "OpenGL/shader_cache.h"
#include "OpenGL/types.h"
#include "OpenGL/types_structs.h"

namespace OpenGL { namespace ShaderCache {

template<class Archive, class T, class Function>
void sequence(Archive& archive, std::vector<T>& values, Function element) {
    uint32_t count = static_cast<uint32_t>(values.size());
    archive(count);
    if constexpr (std::is_same<Archive, Reader>::value) {
        if (!archive.valid || count > 65536 || count > archive.bytes.size() - archive.offset) { archive.valid = false; return; }
        values.resize(count);
    }
    for (auto& value : values) element(archive, value);
}

template<class Archive, class Map>
void mapping(Archive& archive, Map& values) {
    using Key = typename Map::key_type;
    using Value = typename Map::mapped_type;
    if constexpr (std::is_same<Archive, Writer>::value) {
        const std::map<Key, Value> ordered(values.begin(), values.end());
        archive(static_cast<uint32_t>(ordered.size()));
        for (const auto& item : ordered) { archive(item.first); archive(item.second); }
    } else {
        uint32_t count = 0; archive(count);
        if (!archive.valid || count > 65536 || count > archive.bytes.size() - archive.offset) { archive.valid = false; return; }
        values.clear();
        for (uint32_t i = 0; i < count && archive.valid; ++i) {
            Key key{}; Value value{}; archive(key); archive(value);
            if (!values.emplace(key, value).second) archive.valid = false;
        }
    }
}

template<class Archive>
void uniform(Archive& a, ActiveUniformProperties& u) {
    a(u.array_stride); a(u.index); a(u.is_row_major); a(u.location); a(u.binding_point);
    a(u.matrix_stride); a(u.name); a(u.offset); a(u.size); a(u.type); a(u.uniform_block_index); a(u.is_default_uniform);
}

template<class Archive>
void reflection(Archive& a, PostLinkData& data) {
    a(data.link_log); a(data.active_attribute_max_length); a(data.active_uniform_block_max_name_length);
    a(data.active_uniform_max_length); a(data.max_active_attribute_location);
    a(data.gs_input_type); a(data.gs_output_type); a(data.n_max_gs_vertices_generated);
    mapping(a, data.active_attribute_name_to_location_map);
    mapping(a, data.frag_data_locations);
    sequence(a, data.active_attributes, [](auto& ar, auto& v) { ar(v.location); ar(v.name); ar(v.size); ar(v.type); });
    sequence(a, data.active_uniforms, [](auto& ar, auto& v) { uniform(ar, v); });
    sequence(a, data.active_uniform_blocks, [](auto& ar, auto& v) {
        ar(v.binding_point); ar(v.data_size); ar(v.index); ar(v.name);
        ar(v.referenced_by_fs); ar(v.referenced_by_gs); ar(v.referenced_by_vs);
        sequence(ar, v.active_uniforms, [](auto& nested, auto& u) { uniform(nested, u); });
    });
    if constexpr (std::is_same<Archive, Reader>::value) {
        if (!a.valid) return;
        for (const auto& u : data.active_uniforms) {
            if (u.uniform_block_index < -1 || (u.uniform_block_index >= 0 && static_cast<size_t>(u.uniform_block_index) >= data.active_uniform_blocks.size())) { a.valid = false; return; }
            data.active_uniform_by_name_map[u.name] = &u;
            data.index_to_ub_and_uniform_index_pair[u.index] = {u.uniform_block_index, static_cast<uint32_t>(u.index)};
        }
        for (size_t i = 0; i < data.active_uniform_blocks.size(); ++i) {
            const auto& block = data.active_uniform_blocks[i];
            data.active_uniform_block_by_name_map[block.name] = &block;
            for (size_t j = 0; j < block.active_uniforms.size(); ++j)
                data.index_to_ub_and_uniform_index_pair[block.active_uniforms[j].index] = {static_cast<int32_t>(i), static_cast<uint32_t>(j)};
        }
    }
}

inline bool valid_spirv(const std::vector<uint8_t>& bytes) {
    uint32_t magic = 0;
    if (bytes.size() < 20 || bytes.size() % 4 != 0) return false;
    std::memcpy(&magic, bytes.data(), sizeof(magic));
    if (magic != 0x07230203) return false;
    size_t offset = 20;
    while (offset < bytes.size()) {
        uint32_t instruction = 0; std::memcpy(&instruction, bytes.data() + offset, 4);
        const size_t length = (instruction >> 16) * 4;
        if (!length || length > bytes.size() - offset) return false;
        offset += length;
    }
    return true;
}

}}
#endif
