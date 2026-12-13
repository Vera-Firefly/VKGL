#include "OpenGL/draw_geometry.h"
#include "OpenGL/shader_source.h"
#include "OpenGL/uniform_data.h"
#include "OpenGL/submission_batch.h"
#include "OpenGL/draw_pass_batch.h"
#include "OpenGL/vertex_input_conversion.h"
#include "OpenGL/buffer_shadow.h"
#include <cassert>
#include <cstdio>
#include <limits>
#include <fstream>

static float read_float(const std::vector<uint8_t>& bytes, size_t offset)
{
    float value;
    memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

int main(int argc, char** argv)
{
    {
        struct Block { bool is_default_uniform_buffer; };
        struct Resource { uint32_t binding; bool is_sampler; std::vector<Block> buffer_blocks; };
        std::vector<Resource> layout{{0, true, {}}, {UINT32_MAX, false, {}}};
        using OpenGL::UniformData::uses_dynamic_offset;
        assert(!uses_dynamic_offset(layout));
        layout.push_back({2, false, {{true}}});
        assert(uses_dynamic_offset(layout));
        layout.push_back({3, false, {{false}}});
        assert(!uses_dynamic_offset(layout));
        layout.pop_back();
        layout.back().buffer_blocks.push_back({true});
        assert(!uses_dynamic_offset(layout));
        layout.back().buffer_blocks = {{false}};
        assert(!uses_dynamic_offset(layout));
    }
    {
        std::string source = "gl_Vertex gl_VertexID gl_Normal gl_NormalExtra vkgl_custom _vkgl_custom\n"
            "attribute vec4 position; varying vec2 uv; gl_FragData[1] = texture2DLod(tex, uv, 0);\n"
            "shadow2DProj(tex, uv); ftransform (); // gl_Vertex texture2D(x)\n"
            "/* gl_FragData */\n#line 1 \"gl_Vertex\"\n";
        OpenGL::ShaderSource::rewrite_compatibility_identifiers(source, true, false);
        assert(source == "vkgl_gl_Vertex gl_VertexID vkgl_gl_Normal gl_NormalExtra _vkgl_custom _vkgl_custom\n"
            "in vec4 position; out vec2 uv; vkgl_gl_FragData[1] = textureLod(tex, uv, 0);\n"
            "textureProj(tex, uv); vkgl_ftransform (); // gl_Vertex texture2D(x)\n"
            "/* gl_FragData */\n#line 1 \"gl_Vertex\"\n");
        source = "varying vec4 color; attribute vec4 attr; texture2DValue = 1; texture3D(tex,p);";
        OpenGL::ShaderSource::rewrite_compatibility_identifiers(source, false, true);
        assert(source == "in vec4 color; attribute vec4 attr; texture2DValue = 1; texture(tex,p);");
    }
    {
        OpenGL::BufferShadow shadow;
        const uint8_t initial[] = {1, 2, 3, 4};
        shadow.allocate(1, sizeof(initial), initial);
        uint8_t bytes[4]{};
        assert(shadow.read(1, 0, 4, bytes) && std::memcmp(bytes, initial, 4) == 0);
        const uint8_t changed = 9;
        shadow.write(1, 1, 1, &changed);
        assert(shadow.read(1, 0, 4, bytes) && bytes[0] == 1 && bytes[1] == 9 && bytes[2] == 3);
        assert(!shadow.read(1, 3, 2, bytes));
        shadow.erase(1);
        assert(!shadow.read(1, 0, 4, bytes));
        shadow.allocate(1, 4, nullptr);
        assert(shadow.read(1, 0, 4, bytes) && bytes[1] == 0);
        shadow.allocate(1, 2 * 1024 * 1024, nullptr);
        assert(!shadow.read(1, 0, 4, bytes));
    }
    {
        const std::vector<uint32_t> shader = {
            0x07230203, 0x10000, 0, 14, 0,
            (4u << 16) | 71, 5, 30, 11,
            (3u << 16) | 22, 1, 32,
            (4u << 16) | 23, 2, 1, 4,
            (4u << 16) | 32, 3, 1, 2,
            (4u << 16) | 59, 3, 5, 1,
            (4u << 16) | 21, 6, 32, 1,
            (4u << 16) | 32, 7, 1, 1,
            (5u << 16) | 54, 1, 8, 0, 9,
            (5u << 16) | 65, 7, 10, 5, 11,
            (4u << 16) | 61, 1, 12, 10,
            (4u << 16) | 61, 2, 13, 5,
            (1u << 16) | 56
        };
        assert(OpenGL::VertexInputConversion::rewrite(shader, {}) == shader);
        assert(OpenGL::VertexInputConversion::rewrite(shader, {{3, true}}) == shader);
        assert(OpenGL::VertexInputConversion::integer_inputs(shader).empty());
        for (bool signed_input : {false, true}) {
            const auto converted = OpenGL::VertexInputConversion::rewrite(shader, {{11, signed_input}});
            assert(OpenGL::VertexInputConversion::integer_inputs(converted).at(11) == signed_input);
            size_t conversions = 0, integers = 0;
            bool type_seen = false;
            for (size_t at = 5; at < converted.size(); at += converted[at] >> 16) {
                const auto op = converted[at] & 65535;
                if (op == 21 && converted[at + 3] == uint32_t(signed_input)) { ++integers; type_seen = true; }
                if (op == 59 && converted[at + 2] == 5) assert(type_seen);
                if (op == (signed_input ? 111u : 112u)) {
                    ++conversions;
                    assert(converted[at + 2] == 12 || converted[at + 2] == 13);
                }
            }
            assert(integers == 1 && conversions == 2);
        }
        auto truncated = shader; truncated[5] = 0;
        assert(OpenGL::VertexInputConversion::rewrite(truncated, {{11, true}}) == truncated);
    }
    {
        std::string legacy = "#version 120\n#define FETCH(sample) sample\nfloat sample = 1.; float subsample = sample; // sample\n/* sample */\n#line 1 \"sample\"\n";
        OpenGL::ShaderSource::rename_legacy_identifiers(legacy);
        assert(legacy.find("FETCH(vkgl_legacy_sample) vkgl_legacy_sample") != std::string::npos);
        assert(legacy.find("float subsample = vkgl_legacy_sample;") != std::string::npos);
        assert(legacy.find("// sample\n/* sample */\n#line 1 \"sample\"") != std::string::npos);
        std::string trinary = "#version 330 core\nfloat max3(float a,float b,float c){return max(a,max(b,c));} float x=max3(1.,2.,3.); // max3\n";
        OpenGL::ShaderSource::rename_legacy_identifiers(trinary);
        assert(trinary.find("float vkgl_legacy_max3(") != std::string::npos);
        assert(trinary.find("x=vkgl_legacy_max3(") != std::string::npos);
        assert(trinary.find("// max3") != std::string::npos);
        std::string sampler = "#version 330\nvec4 fetch(sampler2D sampler, vec2 uv) { return texture(sampler, uv); } // sampler\n";
        OpenGL::ShaderSource::rename_legacy_identifiers(sampler);
        assert(sampler.find("sampler2D vkgl_legacy_sampler") != std::string::npos);
        assert(sampler.find("texture(vkgl_legacy_sampler, uv)") != std::string::npos);
        assert(sampler.find("// sampler") != std::string::npos);
        assert(!OpenGL::ShaderSource::uses_identifier("// gl_FragData[0]\n/* gl_FragData */\nlayout(location=0) out vec3 bloomData;", "gl_FragData"));
        assert(!OpenGL::ShaderSource::uses_identifier("#line 1 \"gl_FragData\"\nvec4 gl_FragDataCopy;", "gl_FragData"));
        assert(OpenGL::ShaderSource::uses_identifier("void main(){ gl_FragData[0]=vec4(1); }", "gl_FragData"));
        std::string modern = "#version 450 core\nsample in vec4 color;";
        const auto unchanged = modern;
        OpenGL::ShaderSource::rename_legacy_identifiers(modern);
        assert(modern == unchanged);
        std::string upgraded = "#version 410 core\nfloat sample = 1.; float x = sample; sample /* interpolation */ in vec4 color;";
        OpenGL::ShaderSource::rename_legacy_identifiers(upgraded);
        assert(upgraded.find("float vkgl_legacy_sample = 1.; float x = vkgl_legacy_sample;") != std::string::npos);
        assert(upgraded.find("sample /* interpolation */ in vec4 color;") != std::string::npos);
    }
    {
        using namespace OpenGL::DrawPassBatch;
        int color, sampled, replacement;
        Draw first;
        first.eligible = true;
        first.attachments.push_back({&color, false, 2, 0, 1, 0, 0, 1, 0, 1});
        first.sampled_images.push_back(&sampled);
        Draw next = first;
        next.sampled_images = {&replacement};
        for (int i = 0; i < 4096; ++i) assert(compatible(first, next));
        next.attachments[0].image = &replacement;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].base_mip;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].base_layer;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].location;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].layout;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].aspects;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].depth_layout;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].mip_count;
        assert(!compatible(first, next));
        next = first; ++next.attachments[0].layer_count;
        assert(!compatible(first, next));
        next = first; next.sampled_images = {&color};
        assert(!compatible(first, next));
        next = first; next.eligible = false;
        assert(!compatible(first, next));
        next = first; next.attachments.clear();
        assert(!compatible(first, next));
    }
    {
        using OpenGL::SubmissionBatch::Shape;
        int queue_a, queue_b;
        std::vector<Shape> stream(4096, {&queue_a, true, false, false, false});
        auto end = [&](size_t start) { return OpenGL::SubmissionBatch::end(start, stream.size(),
            [&](size_t index) { return stream[index]; }); };
        assert(end(0) == stream.size());
        stream[0].waits = true;
        stream.back().signals = true;
        assert(end(0) == stream.size());
        stream[100].waits = true;
        assert(end(0) == 100 && end(100) == stream.size());
        stream[150].signals = true;
        assert(end(100) == 151);
        stream[200] = {&queue_a, false, true, true, false};
        assert(end(151) == 200 && end(200) == 201);
        stream[300].queue = &queue_b;
        assert(end(201) == 300 && end(300) == 301);
    }
    std::vector<uint8_t> bytes(128, 0);
    const float matrices[] = {1,2,3,4,5,6,7,8,9, 10,11,12,13,14,15,16,17,18};
    assert(OpenGL::UniformData::write(bytes, 16, 2, 36, 48, 3, 3, matrices));
    assert(read_float(bytes, 16) == 1 && read_float(bytes, 32) == 4 && read_float(bytes, 48) == 7);
    assert(read_float(bytes, 64) == 10 && read_float(bytes, 96) == 16);
    assert(read_float(bytes, 28) == 0 && read_float(bytes, 44) == 0 && read_float(bytes, 60) == 0);
    const auto previous_draw = bytes;
    const float scalar_array[] = {0.25f, 0.75f};
    assert(OpenGL::UniformData::write(bytes, 0, 2, 4, 16, 1, 1, scalar_array));
    assert(read_float(bytes, 0) == 0.25f && read_float(bytes, 16) == 0.75f);
    assert(read_float(previous_draw, 16) == 1);
    const auto before_failure = bytes;
    assert(!OpenGL::UniformData::write(bytes, 120, 2, 36, 48, 3, 3, matrices));
    assert(!OpenGL::UniformData::write(bytes, 0, std::numeric_limits<size_t>::max(), 36, 48, 3, 3, matrices));
    assert(bytes == before_failure);
    const float row_major[] = {1,2,3,4,5,6, 7,8,9,10,11,12};
    assert((OpenGL::UniformData::transpose(row_major, 2, 2, 3) ==
        std::vector<float>{1,3,5,2,4,6, 7,9,11,8,10,12}));

    const int32_t box[] = {-10, 20, 50, 30};
    auto rect = OpenGL::DrawGeometry::scissor(200, 100, true, true, box);
    assert(rect.x == 0 && rect.y == 50 && rect.width == 40 && rect.height == 30);
    rect = OpenGL::DrawGeometry::scissor(200, 100, false, true, box);
    assert(rect.y == 20);
    rect = OpenGL::DrawGeometry::scissor(200, 100, true, false, box);
    assert(rect.x == 0 && rect.y == 0 && rect.width == 200 && rect.height == 100);
    const int32_t outside[] = {300, -50, 40, 20};
    rect = OpenGL::DrawGeometry::scissor(200, 100, true, true, outside);
    assert(rect.width == 0 && rect.height == 0);
    assert(OpenGL::DrawGeometry::viewport_y(100, 20, true) == 80);
    assert(OpenGL::DrawGeometry::viewport_y(100, -20, true) == 120);
    assert(OpenGL::DrawGeometry::viewport_y(100, 20, false) == 20);

    std::string shader = "void main(void) { gl_Position=vec4(0); return; }\nfloat helper() { return 1.; }";
    OpenGL::ShaderSource::convert_vertex_depth(shader);
    assert(shader.find("void vkgl_vertex_main()") != std::string::npos);
    assert(shader.find("gl_Position.z =") > shader.find("float helper()"));
    assert(shader.find("return; }") != std::string::npos);
    if (argc > 1) {
        std::ofstream output(argv[1]);
        output << "#version 450\n" << shader;
        assert(output.good());
    }
    std::string geometry = "#version 460\nlayout(triangles) in;\nlayout(triangle_strip, max_vertices=3) out;\n"
        "void main() { for (int i=0;i<3;++i) { gl_Position=gl_in[i].gl_Position; "
        "if(i==0) EmitVertex(); else EmitVertex(); } EndPrimitive(); }";
    OpenGL::ShaderSource::convert_geometry_depth(geometry);
    assert(geometry.find("#version 460\n#define EmitVertex()") == 0);
    assert(geometry.find("gl_Position = vkgl_emit_position") != std::string::npos);
    if (argc > 2) {
        std::ofstream output(argv[2]);
        output << geometry;
        assert(output.good());
    }
    puts("Render state: PASS (uniform layout, clipping, shader entry point, 4096-command batching, attachment/feedback and synchronization boundaries)");
}
