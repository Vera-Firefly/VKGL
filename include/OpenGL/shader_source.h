#ifndef VKGL_SHADER_SOURCE_H
#define VKGL_SHADER_SOURCE_H

#include <regex>
#include <string>
#include <cctype>
#include <unordered_map>
#include <unordered_set>
#include <string_view>

namespace OpenGL { namespace ShaderSource {
inline const std::regex& cached_regex(const std::string& pattern)
{
    thread_local std::unordered_map<std::string, std::regex> expressions;
    auto found = expressions.find(pattern);
    if (found == expressions.end()) found = expressions.emplace(pattern, std::regex(pattern)).first;
    return found->second;
}
inline bool uses_identifier(const std::string& source, const std::string& identifier)
{
    for (size_t i = 0; i < source.size();) {
        if (source.compare(i, 2, "//") == 0) {
            i = source.find('\n', i + 2);
            if (i == std::string::npos) break;
        } else if (source.compare(i, 2, "/*") == 0) {
            i = source.find("*/", i + 2);
            if (i == std::string::npos) break;
            i += 2;
        } else if (source[i] == '"') {
            ++i;
            while (i < source.size()) {
                if (source[i] == '\\' && i + 1 < source.size()) i += 2;
                else if (source[i++] == '"') break;
            }
        } else if (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_') {
            const auto start = i++;
            while (i < source.size() && (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_')) ++i;
            if (source.compare(start, i - start, identifier) == 0) return true;
        } else ++i;
    }
    return false;
}

inline void rewrite_compatibility_identifiers(std::string& source, bool vertex, bool fragment)
{
    static const std::unordered_set<std::string_view> builtins = {
        "gl_ModelViewMatrix", "gl_ProjectionMatrix", "gl_ModelViewProjectionMatrix", "gl_NormalMatrix",
        "gl_ModelViewMatrixInverse", "gl_ProjectionMatrixInverse", "gl_ModelViewProjectionMatrixInverse",
        "gl_ModelViewMatrixTranspose", "gl_ProjectionMatrixTranspose", "gl_ModelViewProjectionMatrixTranspose",
        "gl_ModelViewMatrixInverseTranspose", "gl_ProjectionMatrixInverseTranspose", "gl_ModelViewProjectionMatrixInverseTranspose",
        "gl_NormalScale", "gl_MaterialParameters", "gl_FrontMaterial", "gl_BackMaterial",
        "gl_LightModelParameters", "gl_LightModel", "gl_LightModelProducts", "gl_FrontLightModelProduct", "gl_BackLightModelProduct",
        "gl_FogParameters", "gl_Fog", "gl_TextureMatrix", "gl_TextureMatrixInverse", "gl_TextureMatrixTranspose",
        "gl_TextureMatrixInverseTranspose", "gl_LightSourceParameters", "gl_LightSource", "gl_LightProducts",
        "gl_FrontLightProduct", "gl_BackLightProduct", "gl_TextureEnvColor",
        "gl_EyePlaneS", "gl_EyePlaneT", "gl_EyePlaneR", "gl_EyePlaneQ",
        "gl_ObjectPlaneS", "gl_ObjectPlaneT", "gl_ObjectPlaneR", "gl_ObjectPlaneQ",
        "gl_Color", "gl_SecondaryColor", "gl_Normal", "gl_Vertex",
        "gl_MultiTexCoord0", "gl_MultiTexCoord1", "gl_MultiTexCoord2", "gl_MultiTexCoord3",
        "gl_MultiTexCoord4", "gl_MultiTexCoord5", "gl_MultiTexCoord6", "gl_MultiTexCoord7",
        "gl_FogCoord", "gl_ClipVertex", "gl_FrontColor", "gl_BackColor", "gl_FrontSecondaryColor", "gl_BackSecondaryColor",
        "gl_TexCoord", "gl_FogFragCoord", "gl_FragColor", "gl_FragData"
    };
    std::string result;
    result.reserve(source.size());
    for (size_t i = 0; i < source.size();) {
        const size_t start = i;
        if (source.compare(i, 2, "//") == 0) {
            i = source.find('\n', i + 2);
            if (i == std::string::npos) i = source.size();
        } else if (source.compare(i, 2, "/*") == 0) {
            i = source.find("*/", i + 2);
            i = i == std::string::npos ? source.size() : i + 2;
        } else if (source[i] == '"') {
            ++i;
            while (i < source.size()) {
                if (source[i] == '\\' && i + 1 < source.size()) i += 2;
                else if (source[i++] == '"') break;
            }
        } else if (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_') {
            do { ++i; } while (i < source.size() &&
                (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_'));
            const std::string_view token(source.data() + start, i - start);
            if (token.substr(0, 5) == "vkgl_") {
                result += '_';
            } else if (builtins.count(token)) {
                result += "vkgl_";
            } else if (token == "attribute" && vertex) {
                result += "in";
                continue;
            } else if (token == "varying" && (vertex || fragment)) {
                result += vertex ? "out" : "in";
                continue;
            } else {
                size_t next = i;
                while (next < source.size() && std::isspace(static_cast<unsigned char>(source[next]))) ++next;
                if (next < source.size() && source[next] == '(') {
                    if (token == "ftransform") {
                        result += "vkgl_";
                    } else {
                        const bool texture = token.substr(0, 7) == "texture";
                        const bool shadow = token.substr(0, 6) == "shadow";
                        const size_t prefix = texture ? 7 : 6;
                        if ((texture || shadow) && token.size() >= prefix + 2 &&
                            token[prefix] >= '1' && token[prefix] <= '3' && token[prefix + 1] == 'D') {
                            result += "texture";
                            result.append(token.data() + prefix + 2, token.size() - prefix - 2);
                            continue;
                        }
                    }
                }
            }
        } else ++i;
        result.append(source, start, i - start);
    }
    source.swap(result);
}

inline void rename_legacy_identifiers(std::string& source)
{
    std::smatch version;
    const bool has_version = std::regex_search(source, version, std::regex("^[ \\t]*#[ \\t]*version[ \\t]+([0-9]+)", std::regex::multiline));
    const int source_version = has_version ? std::stoi(version[1].str()) : 110;
    std::string result;
    result.reserve(source.size());
    for (size_t i = 0; i < source.size();) {
        const size_t start = i;
        if (source.compare(i, 2, "//") == 0) {
            i = source.find('\n', i + 2);
            if (i == std::string::npos) i = source.size();
        } else if (source.compare(i, 2, "/*") == 0) {
            i = source.find("*/", i + 2);
            i = i == std::string::npos ? source.size() : i + 2;
        } else if (source[i] == '"') {
            ++i;
            while (i < source.size()) {
                if (source[i] == '\\' && i + 1 < source.size()) i += 2;
                else if (source[i++] == '"') break;
            }
        } else if (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_') {
            do { ++i; } while (i < source.size() &&
                (std::isalnum(static_cast<unsigned char>(source[i])) || source[i] == '_'));
            const auto token = source.substr(start, i - start);
            size_t next = i;
            while (next < source.size()) {
                if (std::isspace(static_cast<unsigned char>(source[next]))) ++next;
                else if (source.compare(next, 2, "/*") == 0) {
                    const auto end = source.find("*/", next + 2);
                    next = end == std::string::npos ? source.size() : end + 2;
                } else if (source.compare(next, 2, "//") == 0) {
                    next = source.find('\n', next + 2);
                    if (next == std::string::npos) next = source.size();
                } else break;
            }
            size_t end = next;
            while (end < source.size() && (std::isalnum(static_cast<unsigned char>(source[end])) || source[end] == '_')) ++end;
            const auto following = source.substr(next, end - next);
            const bool sample_qualifier = source_version >= 400 &&
                (following == "in" || following == "out" || following == "smooth" || following == "flat" ||
                 following == "noperspective" || following == "centroid" || following == "patch");
            if ((token == "sample" && !sample_qualifier) || (source_version < 450 && token == "sampler") ||
                (source_version < 430 && (token == "min3" || token == "max3" || token == "mid3"))) {
                result += "vkgl_legacy_" + token;
                continue;
            }
        } else ++i;
        result.append(source, start, i - start);
    }
    source.swap(result);
}

// Run the depth conversion after main returns, including early returns.
inline void convert_vertex_depth(std::string& source)
{
    source = std::regex_replace(source, std::regex("\\bvoid\\s+main\\s*\\(\\s*(?:void\\s*)?\\)"),
                                "void vkgl_vertex_main()");
    source += "\nvoid main() { vkgl_vertex_main(); gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n";
}

// Preserve GL clip coordinates between emissions, including vertices reused by the shader.
inline void convert_geometry_depth(std::string& source)
{
    const auto version_end = source.find('\n', source.find("#version"));
    const size_t insertion = version_end == std::string::npos ? 0 : version_end + 1;
    source.insert(insertion,
        "#define EmitVertex() do { vec4 vkgl_emit_position = gl_Position; "
        "gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; "
        "EmitVertex(); gl_Position = vkgl_emit_position; } while (false)\n");
}
}}
#endif
