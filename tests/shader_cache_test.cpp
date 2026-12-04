#include "OpenGL/program_cache.h"
#include <cassert>
#include <thread>

namespace VKGL { namespace Debug {
void assert_failed(const char*, unsigned int, const char*) { std::abort(); }
}}
namespace OpenGL {
const TimeMarker LATEST_SNAPSHOT_AVAILABLE{};
}

static void environment(const char* key, const std::string& value) {
#ifdef _WIN32
    _putenv_s(key, value.c_str());
#else
    setenv(key, value.c_str(), 1);
#endif
}

int main() {
    namespace Cache = OpenGL::ShaderCache;
    const auto root = std::filesystem::temp_directory_path() / ("vkgl-cache-test-" + std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    environment("TMPDIR", root.string());
    const auto fallback = root / "vkgl-shaders";
    environment("VKGL_SHADER_CACHE_DIR", "");
    assert(Cache::resolve_directory() == fallback);
    environment("VKGL_SHADER_CACHE_DIR", "relative/cache");
    assert(Cache::resolve_directory() == fallback);
    const auto invalid = root / "file";
    { std::ofstream file(invalid); file << 'x'; }
    environment("VKGL_SHADER_CACHE_DIR", invalid.string());
    assert(Cache::resolve_directory() == fallback);
    environment("VKGL_SHADER_CACHE_DIR", (invalid / "child").string());
    assert(Cache::resolve_directory() == fallback);
    const auto custom = root / "custom";
    environment("VKGL_SHADER_CACHE_DIR", custom.string());
    assert(Cache::directory() == custom);

    std::string result;
    Cache::store("source-a", "payload-a");
    assert(Cache::load("source-a", result) && result == "payload-a");
    assert(!Cache::load("source-b", result));
    std::filesystem::copy_file(custom / Cache::filename("source-a"), custom / Cache::filename("source-b"));
    assert(!Cache::load("source-b", result));
    auto record = custom / Cache::filename("source-a");
    { std::ofstream file(record, std::ios::binary | std::ios::trunc); file << "truncated"; }
    assert(!Cache::load("source-a", result));
    Cache::store("source-a", "payload-a");
    assert(Cache::load("source-a", result) && result == "payload-a");
    { std::fstream file(record, std::ios::binary | std::ios::in | std::ios::out); file.seekp(-1, std::ios::end); file.put('!'); }
    assert(!Cache::load("source-a", result));
    Cache::store("source-a", "recompiled");
    assert(Cache::load("source-a", result) && result == "recompiled");
    std::thread writer_a([] { for (int i = 0; i < 8; ++i) Cache::store("parallel", "first"); });
    std::thread writer_b([] { for (int i = 0; i < 8; ++i) Cache::store("parallel", "second"); });
    writer_a.join(); writer_b.join();
    assert(Cache::load("parallel", result) && (result == "first" || result == "second"));

    OpenGL::PostLinkData source;
    source.active_attributes.emplace_back("position", 3, 1, OpenGL::VariableType::Vec3);
    source.active_attribute_name_to_location_map["position"] = 3;
    source.frag_data_locations["color"] = 2;
    source.active_attribute_max_length = 9;
    source.max_active_attribute_location = 3;
    source.link_log = "warning";
    source.active_uniform_blocks.emplace_back(0, "Matrices");
    source.active_uniform_blocks[0].binding_point = 4;
    source.active_uniform_blocks[0].data_size = 64;
    source.active_uniform_blocks[0].referenced_by_vs = true;
    OpenGL::ActiveUniformProperties uniform;
    uniform.name = "Matrices.projection";
    uniform.index = 5; uniform.location = 6; uniform.uniform_block_index = 0;
    uniform.type = OpenGL::VariableType::Mat4; uniform.size = 1;
    uniform.is_default_uniform = false; uniform.binding_point = 4; uniform.offset = 0;
    uniform.matrix_stride = 16;
    source.active_uniforms.push_back(uniform);
    source.active_uniform_blocks[0].active_uniforms.push_back(uniform);
    Cache::Writer archive;
    Cache::reflection(archive, source);
    Cache::store("program", archive.bytes);
    assert(Cache::load("program", result));
    Cache::Reader reader{result};
    OpenGL::PostLinkData restored;
    Cache::reflection(reader, restored);
    assert(reader.finished());
    assert(restored.active_attributes[0].location == 3);
    assert(restored.active_attribute_name_to_location_map.at("position") == 3);
    assert(restored.frag_data_locations.at("color") == 2);
    assert(restored.link_log == "warning");
    assert(restored.active_uniform_by_name_map.at(uniform.name) == &restored.active_uniforms[0]);
    assert(restored.active_uniform_block_by_name_map.at("Matrices") == &restored.active_uniform_blocks[0]);
    assert(restored.active_uniforms[0].matrix_stride == 16);
    assert(restored.index_to_ub_and_uniform_index_pair.at(5) == OpenGL::UniformBlockAndUniformIndexPair(0, 0));
    for (size_t i = 0; i < result.size(); ++i) {
        auto truncated = result.substr(0, i);
        Cache::Reader bad{truncated};
        OpenGL::PostLinkData incomplete;
        Cache::reflection(bad, incomplete);
        assert(!bad.finished());
    }
    const std::vector<uint32_t> spirv{0x07230203, 0x00010000, 0, 1, 0, 0x00010000};
    std::vector<uint8_t> bytes(spirv.size() * 4);
    std::memcpy(bytes.data(), spirv.data(), bytes.size());
    assert(Cache::valid_spirv(bytes));
    bytes.back() = 0;
    bytes[22] = 0;
    assert(!Cache::valid_spirv(bytes));
    std::filesystem::remove_all(root);
}
