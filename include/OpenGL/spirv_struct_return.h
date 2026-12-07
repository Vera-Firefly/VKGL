#ifndef VKGL_SPIRV_STRUCT_RETURN_H
#define VKGL_SPIRV_STRUCT_RETURN_H

#include <cstdint>
#include <cstddef>
#include <map>
#include <set>
#include <vector>
#include <utility>

namespace OpenGL { namespace SPIRV {

// Lower structure returns to Function output parameters for driver compatibility.
inline std::vector<uint32_t> lower_structure_returns(const std::vector<uint32_t>& source) {
    if (source.size() < 5 || source[0] != 0x07230203) return source;
    using Instruction = std::vector<uint32_t>;
    std::vector<Instruction> instructions;
    std::set<uint32_t> structures;
    std::map<uint32_t, uint32_t> pointers;
    std::map<uint32_t, Instruction> signatures;
    struct Function { uint32_t result, signature, output = 0; };
    std::map<uint32_t, Function> functions;
    uint32_t void_type = 0;
    for (size_t at = 5; at < source.size();) {
        const auto count = source[at] >> 16, opcode = source[at] & 65535;
        if (!count || count > source.size() - at) return source;
        Instruction op(source.begin() + at, source.begin() + at + count);
        if (opcode == 19 && count == 2) void_type = op[1];
        if (opcode == 30 && count >= 2) structures.insert(op[1]);
        if (opcode == 32 && count == 4 && op[2] == 7) pointers.emplace(op[3], op[1]);
        if (opcode == 33 && count >= 3) signatures.emplace(op[1], op);
        if (opcode == 54 && count == 5 && structures.count(op[1]))
            functions.emplace(op[2], Function{op[1], op[4]});
        instructions.push_back(std::move(op));
        at += count;
    }
    if (functions.empty() || !void_type) return source;

    uint32_t bound = source[3];
    std::vector<Instruction> declarations;
    std::map<uint32_t, uint32_t> new_signatures;
    for (auto& entry : functions) {
        auto& function = entry.second;
        const auto signature = signatures.find(function.signature);
        if (signature == signatures.end()) return source;
        auto& pointer = pointers[function.result];
        if (!pointer) {
            pointer = bound++;
            declarations.push_back({(4u << 16) | 32, pointer, 7, function.result});
        }
        auto& new_signature = new_signatures[function.signature];
        if (!new_signature) {
            new_signature = bound++;
            Instruction op{0, new_signature, void_type};
            op.insert(op.end(), signature->second.begin() + 3, signature->second.end());
            op.push_back(pointer);
            op[0] = (static_cast<uint32_t>(op.size()) << 16) | 33;
            declarations.push_back(std::move(op));
        }
        function.output = bound++;
    }

    std::vector<uint32_t> result(source.begin(), source.begin() + 5);
    auto append = [&](const Instruction& op) { result.insert(result.end(), op.begin(), op.end()); };
    std::vector<Instruction> body, locals;
    Function* function = nullptr;
    bool in_function = false;
    bool parameter_added = false;
    for (auto op : instructions) {
        const auto opcode = op[0] & 65535;
        if (opcode == 54) {
            for (const auto& declaration : declarations) append(declaration);
            declarations.clear();
            in_function = true;
            parameter_added = false;
            const auto found = functions.find(op[2]);
            function = found == functions.end() ? nullptr : &found->second;
            if (function) { op[1] = void_type; op[4] = new_signatures.at(function->signature); }
        }
        if (!in_function) { append(op); continue; }
        if (opcode == 248 && function && !parameter_added) {
            body.push_back({(3u << 16) | 55, pointers.at(function->result), function->output});
            parameter_added = true;
        }
        if (opcode == 57 && op.size() >= 4 && functions.count(op[3])) {
            const auto& target = functions.at(op[3]);
            const auto variable = bound++;
            locals.push_back({(4u << 16) | 59, pointers.at(target.result), variable, 7});
            const auto original_result = op[2];
            op[1] = void_type;
            op[2] = bound++;
            op.push_back(variable);
            op[0] = (static_cast<uint32_t>(op.size()) << 16) | 57;
            body.push_back(std::move(op));
            body.push_back({(4u << 16) | 61, target.result, original_result, variable});
        } else if (opcode == 254 && function && op.size() == 2) {
            body.push_back({(3u << 16) | 62, function->output, op[1]});
            body.push_back({(1u << 16) | 253});
        } else {
            body.push_back(std::move(op));
        }
        if (opcode == 56) {
            bool locals_added = false;
            for (const auto& instruction : body) {
                append(instruction);
                if ((instruction[0] & 65535) == 248 && !locals_added) {
                    for (const auto& local : locals) append(local);
                    locals_added = true;
                }
            }
            body.clear();
            locals.clear();
            in_function = false;
        }
    }
    if (in_function) return source;
    result[3] = bound;
    return result;
}

}}
#endif
