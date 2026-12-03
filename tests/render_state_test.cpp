#include "OpenGL/draw_geometry.h"
#include "OpenGL/shader_source.h"
#include "OpenGL/uniform_data.h"
#include "OpenGL/submission_batch.h"
#include "OpenGL/draw_pass_batch.h"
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
    puts("Render state: PASS (uniform layout, clipping, shader entry point, 4096-command batching, attachment/feedback and synchronization boundaries)");
}
