#ifndef VKGL_VERTEX_INPUT_CONVERSION_H
#define VKGL_VERTEX_INPUT_CONVERSION_H

#include <cstdint>
#include <cstddef>
#include <map>
#include <vector>

namespace OpenGL { namespace VertexInputConversion {
// Signedness for integer vertex formats feeding floating point shader inputs.
using Locations = std::map<uint32_t, bool>;

inline Locations integer_inputs(const std::vector<uint32_t>& source) {
    if (source.size() < 5) return {};
    std::map<uint32_t, uint32_t> elements, pointers, locations;
    std::map<uint32_t, bool> integers;
    std::vector<std::pair<uint32_t, uint32_t>> inputs;
    for (size_t at = 5; at < source.size();) {
        const auto length = source[at] >> 16, op = source[at] & 65535;
        if (!length || length > source.size() - at) return {};
        if (op == 21 && length == 4) integers[source[at + 1]] = source[at + 3] != 0;
        if (op == 23 && length == 4) elements[source[at + 1]] = source[at + 2];
        if (op == 32 && length == 4 && source[at + 2] == 1) pointers[source[at + 1]] = source[at + 3];
        if (op == 71 && length == 4 && source[at + 2] == 30) locations[source[at + 1]] = source[at + 3];
        if (op == 59 && length >= 4 && source[at + 3] == 1) inputs.emplace_back(source[at + 2], source[at + 1]);
        at += length;
    }
    Locations result;
    for (const auto& input : inputs) {
        const auto location = locations.find(input.first), pointer = pointers.find(input.second);
        if (location == locations.end() || pointer == pointers.end()) continue;
        auto type = pointer->second;
        if (elements.count(type)) type = elements.at(type);
        const auto integer = integers.find(type);
        if (integer != integers.end()) result[location->second] = integer->second;
    }
    return result;
}

inline std::vector<uint32_t> rewrite(const std::vector<uint32_t>& source, const Locations& locations) {
    if (source.size() < 5 || locations.empty()) return source;
    struct Type { uint32_t opcode = 0, element = 0, count = 0; };
    std::map<uint32_t, Type> types;
    std::map<uint32_t, uint32_t> variable_locations;
    for (size_t at = 5; at < source.size();) {
        const auto length = source[at] >> 16, op = source[at] & 65535;
        if (!length || length > source.size() - at) return source;
        if (op == 22 && length == 3) types[source[at + 1]] = {op, source[at + 2], 0};
        if (op == 21 && length == 4) types[source[at + 1]] = {op, source[at + 2], source[at + 3]};
        if ((op == 23 || op == 32) && length == 4)
            types[source[at + 1]] = {op, source[at + 2], source[at + 3]};
        if (op == 71 && length == 4 && source[at + 2] == 30)
            variable_locations[source[at + 1]] = source[at + 3];
        at += length;
    }
    uint32_t bound = source[3];
    std::vector<uint32_t> declarations;
    std::map<bool, uint32_t> integers;
    for (const auto& type : types)
        if (type.second.opcode == 21 && type.second.element == 32) integers[type.second.count != 0] = type.first;
    std::map<std::pair<uint32_t, bool>, uint32_t> converted;
    auto integer_type = [&](bool signed_value) {
        auto& id = integers[signed_value];
        if (!id) { id = bound++; declarations.insert(declarations.end(), {(4u << 16) | 21, id, 32, uint32_t(signed_value)}); }
        return id;
    };
    auto value_type = [&](uint32_t original, bool signed_value) -> uint32_t {
        const auto found = types.find(original);
        if (found == types.end()) return 0;
        const auto& type = found->second;
        if (type.opcode == 22 && type.element == 32) return integer_type(signed_value);
        if (type.opcode != 23 || types[type.element].opcode != 22 || types[type.element].element != 32) return 0;
        auto& id = converted[{original, signed_value}];
        if (!id) {
            const auto element = integer_type(signed_value);
            for (const auto& entry : types)
                if (entry.second.opcode == 23 && entry.second.element == element && entry.second.count == type.count) id = entry.first;
            if (!id) { id = bound++; declarations.insert(declarations.end(), {(4u << 16) | 23, id, element, type.count}); }
        }
        return id;
    };
    auto pointer_type = [&](uint32_t original, bool signed_value) -> uint32_t {
        const auto found = types.find(original);
        if (found == types.end() || found->second.opcode != 32 || found->second.element != 1) return 0;
        const auto value = value_type(found->second.count, signed_value);
        if (!value) return 0;
        auto& id = converted[{original, signed_value}];
        if (!id) {
            for (const auto& entry : types)
                if (entry.second.opcode == 32 && entry.second.element == 1 && entry.second.count == value) id = entry.first;
            if (!id) { id = bound++; declarations.insert(declarations.end(), {(4u << 16) | 32, id, 1, value}); }
        }
        return id;
    };
    std::map<uint32_t, bool> pointers;
    std::vector<uint32_t> body;
    std::vector<uint32_t> globals;
    size_t insertion = 0;
    bool in_function = false;
    for (size_t at = 5; at < source.size();) {
        const auto length = source[at] >> 16, op = source[at] & 65535;
        std::vector<uint32_t> instruction(source.begin() + at, source.begin() + at + length);
        if (op == 54 && !in_function) { insertion = body.size() + 5; in_function = true; }
        if (op == 59 && length >= 4 && instruction[3] == 1) {
            const auto loc = variable_locations.find(instruction[2]);
            const auto entry = loc == variable_locations.end() ? locations.end() : locations.find(loc->second);
            if (entry != locations.end()) {
                const auto type = pointer_type(instruction[1], entry->second);
                if (type) { instruction[1] = type; pointers[instruction[2]] = entry->second; }
            }
        }
        if ((op == 65 || op == 66 || op == 83) && length >= 4) {
            const auto pointer = pointers.find(instruction[3]);
            if (pointer != pointers.end()) {
                const auto type = pointer_type(instruction[1], pointer->second);
                if (type) { instruction[1] = type; pointers[instruction[2]] = pointer->second; }
            }
        }
        if (op == 61 && length >= 4) {
            const auto pointer = pointers.find(instruction[3]);
            if (pointer != pointers.end()) {
                const auto original_type = instruction[1], original_result = instruction[2];
                const auto type = value_type(original_type, pointer->second);
                if (type) {
                    instruction[1] = type; instruction[2] = bound++;
                    body.insert(body.end(), instruction.begin(), instruction.end());
                    body.insert(body.end(), {(4u << 16) | (pointer->second ? 111u : 112u), original_type, original_result, instruction[2]});
                    at += length; continue;
                }
            }
        }
        auto& output = op == 59 && !in_function ? globals : body;
        output.insert(output.end(), instruction.begin(), instruction.end());
        at += length;
    }
    if (pointers.empty()) return source;
    std::vector<uint32_t> result(source.begin(), source.begin() + 5);
    result[3] = bound;
    const auto split = insertion ? insertion - 5 : body.size();
    result.insert(result.end(), body.begin(), body.begin() + split);
    result.insert(result.end(), declarations.begin(), declarations.end());
    result.insert(result.end(), globals.begin(), globals.end());
    result.insert(result.end(), body.begin() + split, body.end());
    return result;
}
}}
#endif
