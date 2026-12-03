#ifndef VKGL_SHADER_SOURCE_H
#define VKGL_SHADER_SOURCE_H

#include <regex>
#include <string>

namespace OpenGL { namespace ShaderSource {
// Run the depth conversion after main returns, including early returns.
inline void convert_vertex_depth(std::string& source)
{
    source = std::regex_replace(source, std::regex("\\bvoid\\s+main\\s*\\(\\s*(?:void\\s*)?\\)"),
                                "void vkgl_vertex_main()");
    source += "\nvoid main() { vkgl_vertex_main(); gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5; }\n";
}
}}
#endif
