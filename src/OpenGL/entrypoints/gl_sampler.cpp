#define GLAPI extern __attribute__((visibility("default")))
#include "OpenGL/entrypoints/gl_entry_points_pack.h"
#include "OpenGL/frontend/gl_texture_manager.h"
#include "OpenGL/frontend/gl_state_manager.h"

namespace {
void sampler_error(OpenGL::Context* context, OpenGL::ErrorCode error) {
    if (error != OpenGL::ErrorCode::No_Error)
        static_cast<OpenGL::IContextObjectManagers*>(context)->get_state_manager_ptr()->set_error(error);
}
OpenGL::GLTextureManager* textures(OpenGL::Context* context) {
    return static_cast<OpenGL::IContextObjectManagers*>(context)->get_texture_manager_ptr();
}
}

extern "C" {
GLAPI void glGenSamplers(GLsizei count, GLuint* samplers) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->generate_samplers(count, samplers));
}
GLAPI void glDeleteSamplers(GLsizei count, const GLuint* samplers) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->delete_samplers(count, samplers));
}
GLAPI GLboolean glIsSampler(GLuint sampler) {
    GET_CONTEXT(context)
    return textures(context)->is_sampler(sampler) ? GL_TRUE : GL_FALSE;
}
GLAPI void glBindSampler(GLuint unit, GLuint sampler) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->bind_sampler(unit, sampler));
}
GLAPI void glSamplerParameteri(GLuint sampler, GLenum pname, GLint value) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Int, &value, true));
}
GLAPI void glSamplerParameterf(GLuint sampler, GLenum pname, GLfloat value) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Float, &value, true));
}
GLAPI void glSamplerParameteriv(GLuint sampler, GLenum pname, const GLint* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Int, const_cast<GLint*>(values), true));
}
GLAPI void glGetSamplerParameteriv(GLuint sampler, GLenum pname, GLint* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Int, values, false));
}
GLAPI void glSamplerParameterfv(GLuint sampler, GLenum pname, const GLfloat* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Float, const_cast<GLfloat*>(values), true));
}
GLAPI void glGetSamplerParameterfv(GLuint sampler, GLenum pname, GLfloat* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Float, values, false));
}
GLAPI void glSamplerParameterIiv(GLuint sampler, GLenum pname, const GLint* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Int, const_cast<GLint*>(values), true));
}
GLAPI void glGetSamplerParameterIiv(GLuint sampler, GLenum pname, GLint* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Int, values, false));
}
GLAPI void glSamplerParameterIuiv(GLuint sampler, GLenum pname, const GLuint* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Unsigned_Int, const_cast<GLuint*>(values), true));
}
GLAPI void glGetSamplerParameterIuiv(GLuint sampler, GLenum pname, GLuint* values) {
    GET_CONTEXT(context)
    sampler_error(context, textures(context)->sampler_parameter(sampler, pname,
        OpenGL::GetSetArgumentType::Unsigned_Int, values, false));
}
}
