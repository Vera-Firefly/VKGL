#include "OpenGL/spirv_struct_return.h"
#include <cassert>
#include <fstream>
#include <set>

int main(int argc, char** argv) {
    assert(argc == 3);
    std::ifstream input(argv[1], std::ios::binary | std::ios::ate);
    assert(input && input.tellg() > 20 && input.tellg() % 4 == 0);
    std::vector<uint32_t> source(static_cast<size_t>(input.tellg()) / 4);
    input.seekg(0);
    input.read(reinterpret_cast<char*>(source.data()), source.size() * 4);
    assert(input.good());
    const auto result = OpenGL::SPIRV::lower_structure_returns(source);
    assert(result != source);
    assert(OpenGL::SPIRV::lower_structure_returns(result) == result);
    auto truncated = source;
    truncated.back() = 0;
    assert(OpenGL::SPIRV::lower_structure_returns(truncated) == truncated);

    std::set<uint32_t> structures, returning_functions;
    for (size_t at = 5; at < source.size(); at += source[at] >> 16) {
        const auto opcode = source[at] & 65535;
        if (opcode == 30) structures.insert(source[at + 1]);
        if (opcode == 54 && structures.count(source[at + 1])) returning_functions.insert(source[at + 2]);
    }
    assert(returning_functions.size() == 2);
    size_t calls = 0, returns = 0;
    uint32_t void_type = 0, current_function = 0;
    for (size_t at = 5; at < result.size(); at += result[at] >> 16) {
        const auto opcode = result[at] & 65535;
        if (opcode == 19) void_type = result[at + 1];
        if (opcode == 54) {
            current_function = result[at + 2];
            if (returning_functions.count(current_function)) assert(result[at + 1] == void_type);
        }
        if (opcode == 57 && returning_functions.count(result[at + 3])) {
            ++calls;
            assert(result[at + 1] == void_type);
            const auto next = at + (result[at] >> 16);
            assert((result[next] & 65535) == 61 && structures.count(result[next + 1]));
        }
        if (opcode == 253 && returning_functions.count(current_function)) ++returns;
        assert(opcode != 254);
    }
    assert(calls == 3 && returns == 3);
    std::ofstream output(argv[2], std::ios::binary);
    output.write(reinterpret_cast<const char*>(result.data()), result.size() * 4);
    assert(output.good());
}
