/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "Common/macros.h"
#include "OpenGL/entrypoints/gl_entry_points_pack.h"
#include "OpenGL/frontend/gl_compatibility_manager.h"
#include "OpenGL/types.h"
#include "Anvil/include/misc/types.h"
#include "vkgl_limits.h"
#include <algorithm>
#include <cstring>
#include <cstdio>

OpenGL::GLCompatibilityManager::GLCompatibilityManager(const IContextObjectManagers* in_context_ptr)
    :m_fpe_state(VKGL_MAX_LIGHTS, VKGL_MAX_TEXTURE_COORDS),
     m_object_managers_ptr(in_context_ptr)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
}

OpenGL::GLCompatibilityManager::~GLCompatibilityManager()
{
    FUN_ENTRY(DEBUG_DEPTH);

    m_display_lists.clear();
    m_compiling_list.reset();
    if (m_fpe_vao != 0) OpenGL::vkglDeleteVertexArrays(1, &m_fpe_vao);
    if (m_fpe_quad_buffer != 0) glDeleteBuffers(1, &m_fpe_quad_buffer);
    if (!m_fpe_vertex_buffers.empty())
    {
        glDeleteBuffers(static_cast<GLsizei>(m_fpe_vertex_buffers.size()), m_fpe_vertex_buffers.data());
    }
    {
    	for (auto& program_info_to_id_iterator : m_program_info_to_program_id_map)
    	{
    		auto fpe_program = program_info_to_id_iterator.second;
    		
    		glDeleteProgram(fpe_program);
    	}
	}
}

bool OpenGL::GLCompatibilityManager::FpeProgramInfo::operator==(const FpeProgramInfo& in_obj) const
{
    return EnableAlphaTest == in_obj.EnableAlphaTest && AlphaFunc == in_obj.AlphaFunc &&
           EnableLighting == in_obj.EnableLighting && EnableFogCoord == in_obj.EnableFogCoord &&
           EnableTexCoord == in_obj.EnableTexCoord && EnableTextureUnit == in_obj.EnableTextureUnit &&
           TextureEnvMode == in_obj.TextureEnvMode && TextureCombine == in_obj.TextureCombine && EnableTexMatrix == in_obj.EnableTexMatrix &&
           EnableFog == in_obj.EnableFog && FogMode == in_obj.FogMode &&
           EnableNormal == in_obj.EnableNormal && EnableColor == in_obj.EnableColor &&
           EnableLight == in_obj.EnableLight && EnableColorMaterial == in_obj.EnableColorMaterial &&
           LightModelMode == in_obj.LightModelMode && FrontMaterialMode == in_obj.FrontMaterialMode &&
           BackMaterialMode == in_obj.BackMaterialMode && EnableRescaleNormal == in_obj.EnableRescaleNormal &&
           EnableNormalize == in_obj.EnableNormalize && FlatShading == in_obj.FlatShading;
}

std::size_t OpenGL::GLCompatibilityManager::FpeProgramInfo::operator()(const FpeProgramInfo& in_obj) const noexcept
{
	std::size_t result_hash = 17;
	
	{
    	{
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableAlphaTest );
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableLighting );
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableFogCoord );
            result_hash = result_hash * 31 + std::hash<std::vector<bool> >()( in_obj.EnableTexCoord );
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableFog );
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableNormal );
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableColor );
        }
        for (int n = 0;
        		n < in_obj.EnableTexCoord.size();
        		n++)
        {
        	if (in_obj.EnableTexCoord[n] )
        	{
            	if (in_obj.EnableTextureUnit[n] )
            	{
            		result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableTextureUnit[n] );
            		
                	if (in_obj.TextureEnvMode[n] )
                	{
                		result_hash = result_hash * 31 + std::hash<GLint>()				( in_obj.TextureEnvMode[n] );
                        if (in_obj.TextureEnvMode[n] == GL_COMBINE) {
                            const auto& combine = in_obj.TextureCombine[n];
                            auto add = [&](GLint value) { result_hash = result_hash * 31 + std::hash<GLint>()(value); };
                            add(combine.rgb); add(combine.alpha);
                            for (auto value : combine.rgb_sources) add(value);
                            for (auto value : combine.alpha_sources) add(value);
                            for (auto value : combine.rgb_operands) add(value);
                            for (auto value : combine.alpha_operands) add(value);
                            add(combine.rgb_scale); add(combine.alpha_scale);
                        }
                	}
            	}
            	if (in_obj.EnableTexMatrix[n] )
            	{
            		result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableTexMatrix[n] );
            	}
        	}
        }
        if (in_obj.EnableAlphaTest)
        {
            result_hash = result_hash * 31 + std::hash<int>()				( in_obj.AlphaFunc );
        }
        if (in_obj.EnableFog)
        {
            result_hash = result_hash * 31 + std::hash<int>()				( in_obj.FogMode );
        }
        if (in_obj.EnableLighting)
        {
            result_hash = result_hash * 31 + std::hash<std::vector<bool> >()( in_obj.EnableLight );
            result_hash = result_hash * 31 + std::hash<bool>()				( in_obj.EnableColorMaterial );
            result_hash = result_hash * 31 + std::hash<int>()				( in_obj.LightModelMode );
            
            if (in_obj.EnableColorMaterial)
            {
                result_hash = result_hash * 31 + std::hash<int>()				( in_obj.FrontMaterialMode );
                result_hash = result_hash * 31 + std::hash<int>()				( in_obj.BackMaterialMode );
            }
        }
        if (in_obj.EnableNormal)
        {
            result_hash = result_hash * 31 + std::hash<int>()				( in_obj.EnableRescaleNormal );
            result_hash = result_hash * 31 + std::hash<int>()				( in_obj.EnableNormalize );
        }
    }
    result_hash = result_hash * 31 + std::hash<bool>()(in_obj.FlatShading);
	return result_hash;
}

std::string OpenGL::GLCompatibilityManager::texture_combine_code(size_t unit, const FpeState::FpeTextureEnv::Combine& combine)
{
    const auto suffix = std::to_string(unit);
    const auto prefix = "combine" + suffix;
    auto source = [&](GLint name) -> std::string {
        switch (name) {
            case GL_TEXTURE: return "TexColor" + suffix;
            case GL_CONSTANT: return "gl_TextureEnvColor[" + suffix + "]";
            case GL_PRIMARY_COLOR: return "vColor";
            default:
                if (name >= GL_TEXTURE0 && name < GL_TEXTURE0 + VKGL_MAX_TEXTURE_COORDS)
                    return "TexColor" + std::to_string(name - GL_TEXTURE0);
                return "lFragColor";
        }
    };
    std::string code;
    for (size_t i = 0; i < 3; ++i) {
        auto rgb = source(combine.rgb_sources[i]);
        switch (combine.rgb_operands[i]) {
            case GL_SRC_ALPHA: rgb = "vec3(" + rgb + ".a)"; break;
            case GL_ONE_MINUS_SRC_ALPHA: rgb = "vec3(1.0 - " + rgb + ".a)"; break;
            case GL_ONE_MINUS_SRC_COLOR: rgb = "(vec3(1.0) - " + rgb + ".rgb)"; break;
            default: rgb += ".rgb"; break;
        }
        auto alpha = source(combine.alpha_sources[i]) + ".a";
        if (combine.alpha_operands[i] == GL_ONE_MINUS_SRC_ALPHA) alpha = "(1.0 - " + alpha + ")";
        code += "vec3 " + prefix + "rgb" + std::to_string(i) + " = " + rgb + ";\n";
        code += "float " + prefix + "alpha" + std::to_string(i) + " = " + alpha + ";\n";
    }
    auto operation = [&](GLint mode, const std::string& component) -> std::string {
        const auto a = prefix + component + "0", b = prefix + component + "1", c = prefix + component + "2";
        switch (mode) {
            case GL_REPLACE: return a;
            case GL_MODULATE: return a + " * " + b;
            case GL_ADD: return a + " + " + b;
            case GL_ADD_SIGNED: return a + " + " + b + " - 0.5";
            case GL_INTERPOLATE: return "mix(" + b + ", " + a + ", " + c + ")";
            case GL_SUBTRACT: return a + " - " + b;
            case GL_DOT3_RGB:
            case GL_DOT3_RGBA: return "vec3(4.0 * dot(" + a + " - vec3(0.5), " + b + " - vec3(0.5)))";
            default: return a;
        }
    };
    code += "lFragColor.rgb = clamp((" + operation(combine.rgb, "rgb") + ") * " + std::to_string(combine.rgb_scale) + ".0, 0.0, 1.0);\n";
    if (combine.rgb == GL_DOT3_RGBA) code += "lFragColor.a = lFragColor.r;\n";
    else code += "lFragColor.a = clamp((" + operation(combine.alpha, "alpha") + ") * " + std::to_string(combine.alpha_scale) + ".0, 0.0, 1.0);\n";
    return code;
}

GLenum OpenGL::GLCompatibilityManager::set_texture_env(GLenum target, GLenum name, const GLfloat* values)
{
    if (target != GL_TEXTURE_ENV) return GL_INVALID_ENUM;
    const auto unit = m_fpe_state.state.current_active_texture_unit;
    auto& env = m_fpe_state.texture_env;
    auto& combine = env.combine[unit];
    if (name == GL_TEXTURE_ENV_COLOR) {
        for (size_t i = 0; i < 4; ++i) env.texture_env_color[unit][i] = std::clamp(values[i], 0.0f, 1.0f);
        return GL_NO_ERROR;
    }
    const auto value = static_cast<GLint>(*values);
    auto valid_mode = [](GLint mode, bool rgb) {
        return mode == GL_REPLACE || mode == GL_MODULATE || mode == GL_ADD || mode == GL_ADD_SIGNED ||
            mode == GL_INTERPOLATE || mode == GL_SUBTRACT || (rgb && (mode == GL_DOT3_RGB || mode == GL_DOT3_RGBA));
    };
    if (name == GL_TEXTURE_ENV_MODE) {
        if (value != GL_REPLACE && value != GL_MODULATE && value != GL_DECAL && value != GL_BLEND && value != GL_ADD && value != GL_COMBINE)
            return GL_INVALID_ENUM;
        env.texture_env_mode[unit] = value;
    } else if (name == GL_COMBINE_RGB || name == GL_COMBINE_ALPHA) {
        if (!valid_mode(value, name == GL_COMBINE_RGB)) return GL_INVALID_ENUM;
        (name == GL_COMBINE_RGB ? combine.rgb : combine.alpha) = value;
    } else if ((name >= GL_SOURCE0_RGB && name <= GL_SOURCE2_RGB) || (name >= GL_SOURCE0_ALPHA && name <= GL_SOURCE2_ALPHA)) {
        if (value != GL_TEXTURE && value != GL_CONSTANT && value != GL_PRIMARY_COLOR && value != GL_PREVIOUS &&
            !(value >= GL_TEXTURE0 && value < GL_TEXTURE0 + static_cast<GLint>(env.combine.size()))) return GL_INVALID_ENUM;
        if (name <= GL_SOURCE2_RGB) combine.rgb_sources[name - GL_SOURCE0_RGB] = value;
        else combine.alpha_sources[name - GL_SOURCE0_ALPHA] = value;
    } else if ((name >= GL_OPERAND0_RGB && name <= GL_OPERAND2_RGB) || (name >= GL_OPERAND0_ALPHA && name <= GL_OPERAND2_ALPHA)) {
        const bool rgb = name <= GL_OPERAND2_RGB;
        if (value != GL_SRC_ALPHA && value != GL_ONE_MINUS_SRC_ALPHA && !(rgb && (value == GL_SRC_COLOR || value == GL_ONE_MINUS_SRC_COLOR)))
            return GL_INVALID_ENUM;
        if (rgb) combine.rgb_operands[name - GL_OPERAND0_RGB] = value;
        else combine.alpha_operands[name - GL_OPERAND0_ALPHA] = value;
    } else if (name == GL_RGB_SCALE || name == GL_ALPHA_SCALE) {
        if (*values != 1.0f && *values != 2.0f && *values != 4.0f) return GL_INVALID_VALUE;
        (name == GL_RGB_SCALE ? combine.rgb_scale : combine.alpha_scale) = value;
    } else return GL_INVALID_ENUM;
    return GL_NO_ERROR;
}

bool OpenGL::GLCompatibilityManager::get_texture_env(GLenum target, GLenum name, GLfloat* values) const
{
    if (target != GL_TEXTURE_ENV) return false;
    const auto unit = m_fpe_state.state.current_active_texture_unit;
    const auto& env = m_fpe_state.texture_env;
    const auto& combine = env.combine[unit];
    switch (name) {
        case GL_TEXTURE_ENV_COLOR: std::memcpy(values, glm::value_ptr(env.texture_env_color[unit]), 4 * sizeof(GLfloat)); return true;
        case GL_TEXTURE_ENV_MODE: *values = env.texture_env_mode[unit]; return true;
        case GL_COMBINE_RGB: *values = combine.rgb; return true;
        case GL_COMBINE_ALPHA: *values = combine.alpha; return true;
        case GL_RGB_SCALE: *values = combine.rgb_scale; return true;
        case GL_ALPHA_SCALE: *values = combine.alpha_scale; return true;
        default: break;
    }
    if (name >= GL_SOURCE0_RGB && name <= GL_SOURCE2_RGB) *values = combine.rgb_sources[name - GL_SOURCE0_RGB];
    else if (name >= GL_SOURCE0_ALPHA && name <= GL_SOURCE2_ALPHA) *values = combine.alpha_sources[name - GL_SOURCE0_ALPHA];
    else if (name >= GL_OPERAND0_RGB && name <= GL_OPERAND2_RGB) *values = combine.rgb_operands[name - GL_OPERAND0_RGB];
    else if (name >= GL_OPERAND0_ALPHA && name <= GL_OPERAND2_ALPHA) *values = combine.alpha_operands[name - GL_OPERAND0_ALPHA];
    else return false;
    return true;
}

OpenGL::FpeState* OpenGL::GLCompatibilityManager::get_fpe_state(void)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
	return &m_fpe_state;
}

uint32_t OpenGL::GLCompatibilityManager::get_fpe_program(void)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
	uint32_t result_program = 0;
	
	/*
        //
        // Matrix state. p. 31, 32, 37, 39, 40.
        //
            "uniform mat4  gl_ModelViewMatrix;"
            "uniform mat4  gl_ProjectionMatrix;"
            "uniform mat4  gl_ModelViewProjectionMatrix;"

            //
            // Derived matrix state that provides inverse and transposed versions
            // of the matrices above.
            //
            "uniform mat3  gl_NormalMatrix;"

            "uniform mat4  gl_ModelViewMatrixInverse;"
            "uniform mat4  gl_ProjectionMatrixInverse;"
            "uniform mat4  gl_ModelViewProjectionMatrixInverse;"

            "uniform mat4  gl_ModelViewMatrixTranspose;"
            "uniform mat4  gl_ProjectionMatrixTranspose;"
            "uniform mat4  gl_ModelViewProjectionMatrixTranspose;"

            "uniform mat4  gl_ModelViewMatrixInverseTranspose;"
            "uniform mat4  gl_ProjectionMatrixInverseTranspose;"
            "uniform mat4  gl_ModelViewProjectionMatrixInverseTranspose;"

            //
            // Normal scaling p. 39.
            //
            "uniform float gl_NormalScale;"

            //
            // Material State p. 50, 55.
            //
            "struct gl_MaterialParameters {"
                "vec4  emission;"    // Ecm
                "vec4  ambient;"     // Acm
                "vec4  diffuse;"     // Dcm
                "vec4  specular;"    // Scm
                "float shininess;"   // Srm
            "};"
            "uniform gl_MaterialParameters  gl_FrontMaterial;"
            "uniform gl_MaterialParameters  gl_BackMaterial;"

            //
            // Light State p 50, 53, 55.
            //
            "struct gl_LightSourceParameters {"
                "vec4  ambient;"             // Acli
                "vec4  diffuse;"             // Dcli
                "vec4  specular;"            // Scli
                "vec4  position;"            // Ppli
                "vec4  halfVector;"          // Derived: Hi
                "vec3  spotDirection;"       // Sdli
                "float spotExponent;"        // Srli
                "float spotCutoff;"          // Crli
                                                        // (range: [0.0,90.0], 180.0)
                "float spotCosCutoff;"       // Derived: cos(Crli)
                                                        // (range: [1.0,0.0],-1.0)
                "float constantAttenuation;" // K0
                "float linearAttenuation;"   // K1
                "float quadraticAttenuation;"// K2
            "};"

            "struct gl_LightModelParameters {"
                "vec4  ambient;"       // Acs
            "};"

            "uniform gl_LightModelParameters  gl_LightModel;"

            //
            // Derived state from products of light and material.
            //
            "struct gl_LightModelProducts {"
                "vec4  sceneColor;"     // Derived. Ecm + Acm * Acs
            "};"

            "uniform gl_LightModelProducts gl_FrontLightModelProduct;"
            "uniform gl_LightModelProducts gl_BackLightModelProduct;"

            "struct gl_LightProducts {"
                "vec4  ambient;"        // Acm * Acli
                "vec4  diffuse;"        // Dcm * Dcli
                "vec4  specular;"       // Scm * Scli
            "};"

            //
            // Fog p. 161
            //
            "struct gl_FogParameters {"
                "vec4  color;"
                "float density;"
                "float start;"
                "float end;"
                "float scale;"   //  1 / (gl_FogEnd - gl_FogStart)
            "};"

            "uniform gl_FogParameters gl_Fog;"
            
            //
            // Matrix state. p. 31, 32, 37, 39, 40.
            //
                        "uniform mat4  gl_TextureMatrix[gl_MaxTextureCoords];"

            //
            // Derived matrix state that provides inverse and transposed versions
            // of the matrices above.
            //
                        "uniform mat4  gl_TextureMatrixInverse[gl_MaxTextureCoords];"

                        "uniform mat4  gl_TextureMatrixTranspose[gl_MaxTextureCoords];"

                        "uniform mat4  gl_TextureMatrixInverseTranspose[gl_MaxTextureCoords];"

            //
            // Light State p 50, 53, 55.
            //
                        "uniform gl_LightSourceParameters  gl_LightSource[gl_MaxLights];"

            //
            // Derived state from products of light.
            //
                        "uniform gl_LightProducts gl_FrontLightProduct[gl_MaxLights];"
                        "uniform gl_LightProducts gl_BackLightProduct[gl_MaxLights];"
	*/
	
	
	m_temp_fpe_program_info.EnableTextureUnit.resize(m_fpe_state.state.texture_unit_enabled.size	(), false);
	m_temp_fpe_program_info.TextureEnvMode.resize(m_fpe_state.texture_env.texture_env_mode.size(), 0);
	m_temp_fpe_program_info.EnableLight.resize		(m_fpe_state.state.light_enabled.size			(), false);
	m_temp_fpe_program_info.EnableTexMatrix.resize(m_fpe_state.state.tex_matrix_enabled.size	(), false);
	m_temp_fpe_program_info.EnableTexCoord.resize(m_fpe_state.vertex_arrays.tex_coord_arrays.size(), false);
	
	
	{
			m_temp_fpe_program_info.EnableAlphaTest 	= m_fpe_state.state.alpha_test_enabled;
			m_temp_fpe_program_info.EnableRescaleNormal = m_fpe_state.state.rescale_normal_enabled;
			m_temp_fpe_program_info.EnableNormalize 	= m_fpe_state.state.normalize_enabled;
			m_temp_fpe_program_info.EnableTextureUnit 	= m_fpe_state.state.texture_unit_enabled;
			m_temp_fpe_program_info.TextureEnvMode 	= m_fpe_state.texture_env.texture_env_mode;
            m_temp_fpe_program_info.TextureCombine = m_fpe_state.texture_env.combine;
			m_temp_fpe_program_info.EnableLighting 		= m_fpe_state.state.lighting_enabled;
			m_temp_fpe_program_info.EnableFogCoord 		= m_fpe_state.vertex_arrays.fog_coord_array.enabled;
			m_temp_fpe_program_info.EnableLight 		= m_fpe_state.state.light_enabled;
			m_temp_fpe_program_info.EnableColorMaterial = m_fpe_state.state.color_material_enabled;
			m_temp_fpe_program_info.EnableFog 			= m_fpe_state.state.fog_enabled;
			m_temp_fpe_program_info.EnableTexMatrix 	= m_fpe_state.state.tex_matrix_enabled;
			m_temp_fpe_program_info.EnableNormal 		= m_fpe_state.vertex_arrays.normal_array.enabled;
            m_temp_fpe_program_info.EnableColor = true;
            m_temp_fpe_program_info.FlatShading = shade_model == GL_FLAT;
	
			m_temp_fpe_program_info.AlphaFunc 			= m_fpe_state.alpha_test.alpha_func;
			m_temp_fpe_program_info.FogMode 			= m_fpe_state.fog.mode;
			m_temp_fpe_program_info.LightModelMode 		= m_fpe_state.light.light_model_state.two_side;
			m_temp_fpe_program_info.FrontMaterialMode 	= m_fpe_state.light.front_material_state.mode;
			m_temp_fpe_program_info.BackMaterialMode 	= m_fpe_state.light.back_material_state.mode;
			
			for (int i = 0;
					i < m_fpe_state.vertex_arrays.tex_coord_arrays.size();
					++i)
			{
                m_temp_fpe_program_info.EnableTexCoord[i] = m_fpe_state.state.texture_unit_enabled[i];
			}
            for (size_t i = 0; i < m_temp_fpe_program_info.EnableTextureUnit.size(); ++i) {
                if (!m_temp_fpe_program_info.EnableTextureUnit[i] || m_temp_fpe_program_info.TextureEnvMode[i] != GL_COMBINE) continue;
                const auto& combine = m_temp_fpe_program_info.TextureCombine[i];
                for (auto source : combine.rgb_sources)
                    if (source >= GL_TEXTURE0 && source < GL_TEXTURE0 + static_cast<GLint>(m_temp_fpe_program_info.EnableTexCoord.size()))
                        m_temp_fpe_program_info.EnableTexCoord[source - GL_TEXTURE0] = true;
                for (auto source : combine.alpha_sources)
                    if (source >= GL_TEXTURE0 && source < GL_TEXTURE0 + static_cast<GLint>(m_temp_fpe_program_info.EnableTexCoord.size()))
                        m_temp_fpe_program_info.EnableTexCoord[source - GL_TEXTURE0] = true;
            }
	}
	
	auto program_info_to_id_iterator = m_program_info_to_program_id_map.find(m_temp_fpe_program_info);
	
	if (program_info_to_id_iterator != m_program_info_to_program_id_map.end() )
	{
		result_program = program_info_to_id_iterator->second;
	}
	else
	{
        GLuint vertex_shader_id = 0;
        GLuint fragment_shader_id = 0;
		GLuint program_id;
		
		
		
		
		
		/* process Vertex Shader Code */
		{
    		std::string VertexShaderFramework = 
    
    "#version 120" "\n"
    "" "\n"
    "//Varyings:" "\n"
    "varying lowp vec4 	vColor;" "\n"
    "varying lowp vec2	vFactor;" "\n"
    "" "\n"
    "//local variables:" "\n"
    "highp vec4		lColor;" "\n"
    "highp vec4		lEye;" "\n"
    "highp vec3		lNormal;" "\n"
    "lowp vec4		lMaterialAmbient;" "\n"
    "lowp vec4		lMaterialDiffuse;" "\n"
    "lowp vec4		lMaterialSpecular;" "\n"
    "lowp vec4		lMaterialEmissive;" "\n"
    "float			lMaterialSpecExponent;" "\n"
    "" "\n"
    "//functions:" "\n"
    "////POINT_A////" "\n"
    "////POINT_B////" "\n"
    "" "\n"
    "//main function" "\n"
    "void main(){" "\n"
    "	gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex;" "\n"
    "	lEye = gl_ModelViewMatrix * gl_Vertex;" "\n"
    "	" "\n"
    "	////POINT_G////" "\n"
    "	" "\n"
    "	//Normal" "\n"
    "	////POINT_C////" "\n"
    "	" "\n"
    "	//Lighting" "\n"
    "	////POINT_D////" "\n"
    "	" "\n"
    "	//Fog" "\n"
    "	////POINT_E////" "\n"
    "	" "\n"
    "	//TexCoord" "\n"
    "	////POINT_F////" "\n"
    "	" "\n"
    "}" "\n"
    
        	;
        	
        	std::string VertexShaderComputeFogFunction =
    
    "void ComputeFog(float dist){" "\n"
    "	////POINT_A////" "\n"
    "	vFactor.x = clamp(vFactor.x, 0.0, 1.0);" "\n"
    "}" "\n"
    
    		;
    		
    		/* process VertexShaderComputeFogFunction */
    		{
    			std::string POINT_A = "";
    			
    			auto& FogMode = m_temp_fpe_program_info.FogMode;
    			
    				if(FogMode == GL_LINEAR){
                		POINT_A = "vFactor.x = (gl_Fog.end - dist) * gl_Fog.scale;";
                	} else if(FogMode == GL_EXP){
                		POINT_A = "vFactor.x = exp(-(dist * gl_Fog.density));";
                	} else {
                		POINT_A = "vFactor.x = dist * gl_Fog.density;"
                					"vFactor.x = exp(-(vFactor.x * vFactor.x));";
                	}
            	
            	auto F_A = VertexShaderComputeFogFunction.find("////POINT_A////");
            	VertexShaderComputeFogFunction.replace(F_A, std::string("////POINT_A////").size(), POINT_A);
    		}
    
    
    
    
        	std::string VertexShaderComputeLightFunction =
    
    "vec4 ComputeLightFrom(int i){" "\n"
    "	highp vec3 	dpos;" "\n"
    "	highp vec4	col;" "\n"
    "	float 	dist, dist2, spot;" "\n"
    "	float 	att;" "\n"
    "	float 	ndoth, ndotl;" "\n"
    "	" "\n"
    "	dpos = gl_LightSource[i].position.xyz;" "\n"
    "	att = 1.0;	" "\n"
    "" "\n"
    "	if (gl_LightSource[i].position.w != 0.0){" "\n"
    "		dpos -= lEye.xyz;" "\n"
    "		" "\n"
    "		if (gl_LightSource[i].constantAttenuation != 1.0 || gl_LightSource[i].linearAttenuation != 0.0 ||" "\n"
    "			gl_LightSource[i].quadraticAttenuation != 0.0){" "\n"
    "			dist2 = dot(dpos, dpos);" "\n"
    "			dist = sqrt(dist2);" "\n"
    "			att = 1.0 / dot(vec3(gl_LightSource[i].constantAttenuation, gl_LightSource[i].linearAttenuation, gl_LightSource[i].quadraticAttenuation), vec3(1.0, dist, dist2));" "\n"
    "		}" "\n"
    "		" "\n"
    "		dpos = normalize(dpos);" "\n"
    "		if(gl_LightSource[i].spotCutoff < 180.0){" "\n"
    "			spot = dot(-dpos, gl_LightSource[i].spotDirection);" "\n"
    "			if(spot >= cos(radians(gl_LightSource[i].spotCutoff))){" "\n"
    "				att *= pow(spot, gl_LightSource[i].spotExponent);" "\n"
    "			} else {" "\n"
    "				return vec4(0,0,0,0);" "\n"
    "			}" "\n"
    "		}" "\n"
    "	}" "\n"
    "	" "\n"
    "	col = (gl_LightSource[i].ambient * lMaterialAmbient);" "\n"
    "	ndotl = dot(lNormal, dpos);" "\n"
    "	if (ndotl > 0.0){" "\n"
    "		col += ndotl * (gl_LightSource[i].diffuse * lMaterialDiffuse);" "\n"
    "	}" "\n"
    "	" "\n"
    "	dpos.z += 1.0;" "\n"
    "	dpos = normalize(dpos);" "\n"
    "	ndoth = dot(lNormal, dpos);" "\n"
    "	if (ndoth > 0.0){ " "\n"
    "		col += pow(ndoth, lMaterialSpecExponent) * (lMaterialSpecular * gl_LightSource[i].specular);" "\n"
    "	}" "\n"
    "	" "\n"
    "	return att * col;" "\n"
    "}" "\n"
    "" "\n"
    "void ComputeLighting(){" "\n"
    "" "\n"
    "	if (!(lNormal.z < 0.0 && ////POINT_A////)){" "\n"
    "    	lMaterialAmbient = gl_FrontMaterial.ambient;" "\n"
    "    	lMaterialDiffuse = gl_FrontMaterial.diffuse;" "\n"
    "    	lMaterialSpecular = gl_FrontMaterial.specular;" "\n"
    "    	lMaterialEmissive = gl_FrontMaterial.emission;" "\n"
    "    	lMaterialSpecExponent = gl_FrontMaterial.shininess;" "\n"
    "    	////POINT_B////" "\n"
    "	} else {" "\n"
    "		lNormal = -lNormal;" "\n"
    "    	lMaterialAmbient = gl_BackMaterial.ambient;" "\n"
    "    	lMaterialDiffuse = gl_BackMaterial.diffuse;" "\n"
    "    	lMaterialSpecular = gl_BackMaterial.specular;" "\n"
    "    	lMaterialEmissive = gl_BackMaterial.emission;" "\n"
    "    	lMaterialSpecExponent = gl_BackMaterial.shininess;" "\n"
    "    	////POINT_C////" "\n"
    "	}	" "\n"
    "		" "\n"
    "	vColor = lMaterialEmissive + lMaterialAmbient * gl_LightModel.ambient;" "\n"
    "	////POINT_D////" "\n"
    "	vColor.w = lMaterialDiffuse.w;" "\n"
    "}" "\n"
    
    		;
    
        	/* process VertexShaderComputeLightFunction */
    		{
    			std::string POINT_A = "";
    			std::string POINT_B = "";
    			std::string POINT_C = "";
    			std::string POINT_D = "";
    			
    			auto& LightModel_mode = m_temp_fpe_program_info.LightModelMode;
    			auto& EnableColorMaterial = m_temp_fpe_program_info.EnableColorMaterial;
    			auto& FrontMaterial_mode = m_temp_fpe_program_info.FrontMaterialMode;
    			auto& BackMaterial_mode = m_temp_fpe_program_info.BackMaterialMode;
    			auto& EnableLight = m_temp_fpe_program_info.EnableLight;
    			
    			
    			
    				if(LightModel_mode == GL_TRUE){
                		POINT_A = "true";
                	} else {
                		POINT_A = "false";
                	}
                	
                	if (EnableColorMaterial){
                		if (FrontMaterial_mode == GL_AMBIENT){
                			POINT_B = "lMaterialAmbient = lColor;";
                		} else if (FrontMaterial_mode == GL_DIFFUSE){
                			POINT_B = "lMaterialDiffuse = lColor;";
                		} else if (FrontMaterial_mode == GL_AMBIENT_AND_DIFFUSE){
                			POINT_B = "lMaterialAmbient = lColor;"
                						"lMaterialDiffuse = lColor;";
                		} else if (FrontMaterial_mode == GL_SPECULAR){
                			POINT_B = "lMaterialSpecular = lColor;";
                		} else {
                			POINT_B = "lMaterialEmissive =  lColor;";
                		}
                	}
                	
                	if (EnableColorMaterial){
                		if (BackMaterial_mode == GL_AMBIENT){
                			POINT_C = "lMaterialAmbient = lColor;";
                		} else if (BackMaterial_mode == GL_DIFFUSE){
                			POINT_C = "lMaterialDiffuse = lColor;";
                		} else if (BackMaterial_mode == GL_AMBIENT_AND_DIFFUSE){
                			POINT_C = "lMaterialAmbient = lColor;"
                                        "lMaterialDiffuse = lColor;";
                		} else if (BackMaterial_mode == GL_SPECULAR){
                			POINT_C = "lMaterialSpecular = lColor;";
                		} else {
                			POINT_C = "lMaterialEmissive =  lColor;";
                		}
                	}
                	
                	for(int i = 0; i < EnableLight.size(); i++){
                		if (EnableLight[i]){
                			POINT_D += string_format("vColor += ComputeLightFrom(%d);\n", i);
                		}
                	}
                	
            	
            	auto F_A = VertexShaderComputeLightFunction.find("////POINT_A////");
            	VertexShaderComputeLightFunction.replace(F_A, std::string("////POINT_A////").size(), POINT_A);
            	auto F_B = VertexShaderComputeLightFunction.find("////POINT_B////");
            	VertexShaderComputeLightFunction.replace(F_B, std::string("////POINT_B////").size(), POINT_B);
            	auto F_C = VertexShaderComputeLightFunction.find("////POINT_C////");
            	VertexShaderComputeLightFunction.replace(F_C, std::string("////POINT_C////").size(), POINT_C);
            	auto F_D = VertexShaderComputeLightFunction.find("////POINT_D////");
            	VertexShaderComputeLightFunction.replace(F_D, std::string("////POINT_D////").size(), POINT_D);
    		}
        	
        	/* process VertexShaderFramework */
    		{
    			std::string POINT_A = "";
    			std::string POINT_B = "";
    			std::string POINT_C = "";
    			std::string POINT_D = "";
    			std::string POINT_E = "";
    			std::string POINT_F = "";
    			std::string POINT_G = "";
    			
    			auto& EnableNormal 			= m_temp_fpe_program_info.EnableNormal;
    			auto& EnableRescaleNormal = m_temp_fpe_program_info.EnableRescaleNormal;
    			auto& EnableNormalize 		= m_temp_fpe_program_info.EnableNormalize;
    			auto& EnableLighting 		= m_temp_fpe_program_info.EnableLighting;
    			auto& EnableColor 			= m_temp_fpe_program_info.EnableColor;
    			auto& EnableFog 			= m_temp_fpe_program_info.EnableFog;
    			auto& EnableFogCoord 		= m_temp_fpe_program_info.EnableFogCoord;
    			auto& EnableTexCoord 		= m_temp_fpe_program_info.EnableTexCoord;
    			auto& EnableTexMatrix 		= m_temp_fpe_program_info.EnableTexMatrix;
    			
    			
    			
                	if (EnableColor){
                        POINT_G += string_format("lColor = gl_Color;");
                	} else {
                        POINT_G += string_format("lColor = gl_Color;");
                	}
                	
                    if (EnableNormal || EnableLighting){
                		POINT_C += string_format("lNormal = gl_NormalMatrix * gl_Normal;");
                    	if (EnableRescaleNormal){
                    		POINT_C += string_format("lNormal = gl_NormalScale * lNormal;");
                    	}
                    	if (EnableNormalize){
                    		POINT_C += string_format("lNormal = normalize(lNormal);");
                    	}
                	}
                	
                	if (EnableLighting){
                		POINT_B += VertexShaderComputeLightFunction;
                		POINT_D += string_format("ComputeLighting();");
                	} else {
                		POINT_D += string_format("vColor = lColor;");
                	}
                	
                	POINT_E += string_format("vFactor.x = 1.0;");
                	if (EnableFog){
                		POINT_A += VertexShaderComputeFogFunction;
                		if (EnableFogCoord){
                			POINT_E += string_format("ComputeFog(gl_FogCoord);");
                		}else{
                            POINT_E += string_format("ComputeFog(abs(lEye.z));");
                		}	
                	}
                	
                	for(int i = 0; i < EnableTexCoord.size(); i++){
                		if (EnableTexCoord[i]){
                            if (EnableTexMatrix[i])
                                POINT_F += string_format("gl_TexCoord[%d] = gl_TextureMatrix[%d] * gl_MultiTexCoord%d", i, i, i);
                            else
                                POINT_F += string_format("gl_TexCoord[%d] = gl_MultiTexCoord%d", i, i);
            				POINT_F += string_format(";\n");
                		}
                	}
            	
            	
            	
            	auto F_A = VertexShaderFramework.find("////POINT_A////");
            	VertexShaderFramework.replace(F_A, std::string("////POINT_A////").size(), POINT_A);
            	auto F_B = VertexShaderFramework.find("////POINT_B////");
            	VertexShaderFramework.replace(F_B, std::string("////POINT_B////").size(), POINT_B);
            	auto F_C = VertexShaderFramework.find("////POINT_C////");
            	VertexShaderFramework.replace(F_C, std::string("////POINT_C////").size(), POINT_C);
            	auto F_D = VertexShaderFramework.find("////POINT_D////");
            	VertexShaderFramework.replace(F_D, std::string("////POINT_D////").size(), POINT_D);
            	auto F_E = VertexShaderFramework.find("////POINT_E////");
            	VertexShaderFramework.replace(F_E, std::string("////POINT_E////").size(), POINT_E);
            	auto F_F = VertexShaderFramework.find("////POINT_F////");
            	VertexShaderFramework.replace(F_F, std::string("////POINT_F////").size(), POINT_F);
            	auto F_G = VertexShaderFramework.find("////POINT_G////");
            	VertexShaderFramework.replace(F_G, std::string("////POINT_G////").size(), POINT_G);
    		}
        	
            if (m_temp_fpe_program_info.FlatShading)
                VertexShaderFramework.replace(VertexShaderFramework.find("varying lowp vec4"), 7, "flat varying");
            const char* vsh_str = VertexShaderFramework.c_str();
        	
        	vertex_shader_id = glCreateShader(GL_VERTEX_SHADER);
        	
        	glShaderSource(vertex_shader_id, 1, &vsh_str, NULL);
			
			glCompileShader(vertex_shader_id);
			
			{
    			int success;
                glGetShaderiv(vertex_shader_id, GL_COMPILE_STATUS, &success);
                
                vkgl_assert(success);
                if (!success)
                {
                    char infoLog[1024];
                    glGetShaderInfoLog(vertex_shader_id, 1024, NULL, infoLog);
                    std::fprintf(stderr, "VKGL fixed-function vertex shader compilation failed: %s\n", infoLog);
                    glDeleteShader(vertex_shader_id);
                    m_program_info_to_program_id_map[m_temp_fpe_program_info] = 0;
                    return 0;
                }
        	}
        	
        	
    	}
    	
		/* process Fragment Shader Code */
		{
    		std::string FragmentShaderFramework = 
    
    "#version 120" "\n"
    "" "\n"
    "//Uniforms:" "\n"
    "////SAMPLERS////" "\n"
    "uniform float _gl_AlphaRef;" "\n"
    "" "\n"
    "//Varyings:" "\n"
    "varying lowp vec4 	vColor;" "\n"
    "varying lowp vec2	vFactor;" "\n"
    "" "\n"
    "//local variables:" "\n"
    "vec4 lFragColor;" "\n"
    "" "\n"
    "//main function" "\n"
    "void main(){" "\n"
    "	////POINT_D////" "\n"
    "	" "\n"
    "	//Texture" "\n"
    "	////POINT_A////" "\n"
    "	" "\n"
    "	//Fog" "\n"
    "	////POINT_B////" "\n"
    "	" "\n"
    "	//AlphaTest" "\n"
    "	////POINT_C////" "\n"
    "	" "\n"
    "	////POINT_E////" "\n"
    "}" "\n"
    
        	;
        	
        	
        	/* process FragmentShaderFramework */
    		{
    			std::string POINT_A = "";
    			std::string POINT_B = "";
    			std::string POINT_C = "";
    			std::string POINT_D = "lFragColor = vColor;";
    			std::string POINT_E = "gl_FragColor = lFragColor;";
    			
    			auto& EnableAlphaTest 		= m_temp_fpe_program_info.EnableAlphaTest;
    			auto& AlphaFunc 			= m_temp_fpe_program_info.AlphaFunc;
    			auto& EnableFog 			= m_temp_fpe_program_info.EnableFog;
    			auto& TextureEnvMode 			= m_temp_fpe_program_info.TextureEnvMode;
    			auto& EnableTextureUnit 	= m_temp_fpe_program_info.EnableTextureUnit;
    			auto& EnableTexCoord 		= m_temp_fpe_program_info.EnableTexCoord;
    			
    			
    			
                    if (EnableAlphaTest){
                        switch(AlphaFunc){
                            case GL_NEVER:
                                POINT_C += string_format("%s", "discard;");
                                break;
                
                            case GL_LESS:
                                POINT_C += string_format("%s", "if (lFragColor.w >= _gl_AlphaRef) discard;");
                                break;
                
                            case GL_EQUAL:
                                POINT_C += string_format("%s", "if (lFragColor.w != _gl_AlphaRef) discard;");
                                break;
                
                            case GL_LEQUAL:
                                POINT_C += string_format("%s", "if (lFragColor.w > _gl_AlphaRef) discard;");
                                break;
                
                            case GL_GREATER:
                                POINT_C += string_format("%s", "if (lFragColor.w <= _gl_AlphaRef) discard;");
                                break;
                
                            case GL_NOTEQUAL:
                                POINT_C += string_format("%s", "if (lFragColor.w == _gl_AlphaRef) discard;");
                                break;
                
                            case GL_GEQUAL:
                                POINT_C += string_format("%s", "if (lFragColor.w < _gl_AlphaRef) discard;");
                                break;
                
                            default:
                                vkgl_assert_fail();
                
                        }
                    }
                	
                	if (EnableFog){
                        POINT_B += string_format("lFragColor.rgb = mix(gl_Fog.color.rgb, lFragColor.rgb, vFactor.x);");
                	}
                	
                	for(int i = 0; i < EnableTexCoord.size(); i++){
                        if (EnableTexCoord[i]){
                            POINT_A += string_format("vec4 TexColor%d = texture2DProj(_gl_TexSampler%d, gl_TexCoord[%d]);", i, i, i);
                			POINT_A += string_format("\n");
            			}
        			}
                	for(int i = 0; i < EnableTexCoord.size(); i++){
                		if (EnableTexCoord[i] && EnableTextureUnit[i]){
                            switch(TextureEnvMode[i])
                            {
                                case GL_REPLACE:
                                    POINT_A += string_format("lFragColor = TexColor%d;", i);
                                    break;
                
                                case GL_MODULATE:
                                    POINT_A += string_format("lFragColor *= TexColor%d;", i);
                                    break;
                
                                case GL_DECAL:
                                    POINT_A += string_format("lFragColor.rgb = mix(lFragColor.rgb, TexColor%d.rgb, TexColor%d.a);", i, i);
                                    break;
                
                                case GL_BLEND:
                                    POINT_A += string_format("lFragColor.rgb = mix(lFragColor.rgb, gl_TextureEnvColor[%d].rgb, TexColor%d.rgb);", i, i);
                                    POINT_A += string_format("lFragColor.a *= TexColor%d.a;", i);
                                    break;
                
                                case GL_ADD:
                                    POINT_A += string_format("lFragColor.rgb += TexColor%d.rgb;", i);
                                    POINT_A += string_format("lFragColor.a *= TexColor%d.a;", i);
                                    break;
                
                                case GL_COMBINE:
                                    POINT_A += texture_combine_code(i, m_temp_fpe_program_info.TextureCombine[i]);
                                    break;
                
                            	default:
                            		vkgl_assert_fail();
                            
                            }
                            POINT_A += string_format("\n");
                        }
                	}
                	
            	
            	
            	
            	auto F_A = FragmentShaderFramework.find("////POINT_A////");
            	FragmentShaderFramework.replace(F_A, std::string("////POINT_A////").size(), POINT_A);
            	auto F_B = FragmentShaderFramework.find("////POINT_B////");
            	FragmentShaderFramework.replace(F_B, std::string("////POINT_B////").size(), POINT_B);
            	auto F_C = FragmentShaderFramework.find("////POINT_C////");
            	FragmentShaderFramework.replace(F_C, std::string("////POINT_C////").size(), POINT_C);
            	auto F_D = FragmentShaderFramework.find("////POINT_D////");
            	FragmentShaderFramework.replace(F_D, std::string("////POINT_D////").size(), POINT_D);
            	auto F_E = FragmentShaderFramework.find("////POINT_E////");
            	FragmentShaderFramework.replace(F_E, std::string("////POINT_E////").size(), POINT_E);
    		}
        	
            if (m_temp_fpe_program_info.FlatShading)
                FragmentShaderFramework.replace(FragmentShaderFramework.find("varying lowp vec4"), 7, "flat varying");
            std::string samplers;
            for (size_t i = 0; i < m_temp_fpe_program_info.EnableTextureUnit.size(); ++i)
                if (m_temp_fpe_program_info.EnableTexCoord[i])
                    samplers += string_format("uniform sampler2D _gl_TexSampler%d;\n", int(i));
            FragmentShaderFramework.replace(FragmentShaderFramework.find("////SAMPLERS////"), std::strlen("////SAMPLERS////"), samplers);
            const char* fsh_str = FragmentShaderFramework.c_str();
        	
        	fragment_shader_id = glCreateShader(GL_FRAGMENT_SHADER);
        	
        	glShaderSource(fragment_shader_id, 1, &fsh_str, NULL);
			
			glCompileShader(fragment_shader_id);
			
			{
    			int success;
                glGetShaderiv(fragment_shader_id, GL_COMPILE_STATUS, &success);
                
                vkgl_assert(success);
                if (!success)
                {
                    char infoLog[1024];
                    glGetShaderInfoLog(fragment_shader_id, 1024, NULL, infoLog);
                    std::fprintf(stderr, "VKGL fixed-function fragment shader compilation failed: %s\n", infoLog);
                    glDeleteShader(vertex_shader_id);
                    glDeleteShader(fragment_shader_id);
                    m_program_info_to_program_id_map[m_temp_fpe_program_info] = 0;
                    return 0;
                }
        	}
    	}
    	
    	
    	
    	
    	program_id = glCreateProgram();
    	
    	glAttachShader(program_id, vertex_shader_id);
        glAttachShader(program_id, fragment_shader_id);
        
        glLinkProgram(program_id);
        
		{
			int success;
            glGetProgramiv(program_id, GL_LINK_STATUS, &success);
            
            vkgl_assert(success);
            if (!success)
            {
                char infoLog[1024];
                glGetProgramInfoLog(program_id, 1024, NULL, infoLog);
                std::fprintf(stderr, "VKGL fixed-function program linking failed: %s\n", infoLog);
                glDeleteShader(vertex_shader_id);
                glDeleteShader(fragment_shader_id);
                glDeleteProgram(program_id);
                m_program_info_to_program_id_map[m_temp_fpe_program_info] = 0;
                return 0;
            }
    	}
    	
        glDeleteShader(vertex_shader_id);
        glDeleteShader(fragment_shader_id);
        m_program_id_to_program_state_map[program_id].fixed_function = true;
        m_program_info_to_program_id_map[m_temp_fpe_program_info] = program_id;
    	
    	result_program = program_id;
    	
	}
	
	
	
	return result_program;
}

bool OpenGL::GLCompatibilityManager::update_fpe_vertex_buffers(GLsizei in_vertex_num)
{
    FUN_ENTRY(DEBUG_DEPTH);

    if (in_vertex_num <= 0)
    {
        return true;
    }

    using ClientArray = OpenGL::FpeState::FpeVertexArrays::FpeClientArray;
    struct ClientRange
    {
        ClientArray* array;
        uintptr_t begin;
        uintptr_t end;
    };
    std::vector<ClientRange> ranges;
    for (uint32_t i = 0; i < 7 + m_fpe_state.vertex_arrays.tex_coord_arrays.size(); ++i)
    {
        auto* array = get_fpe_client_array_ptr(i);
        if (!array->enabled || array->bound_buffer != 0)
        {
            continue;
        }

        const auto element_size = static_cast<uintptr_t>(array->size) *
            OpenGL::Utils::get_n_bytes_for_vertex_attribute_array_type(
                OpenGL::Utils::get_vertex_attribute_array_type_for_gl_enum(array->type));
        const auto stride = array->stride == 0 ? element_size : static_cast<uintptr_t>(array->stride);
        const auto begin = reinterpret_cast<uintptr_t>(array->pointer);
        if (array->pointer == nullptr || array->size <= 0 || array->stride < 0 ||
            element_size == 0 || begin > UINTPTR_MAX - element_size ||
            static_cast<uintptr_t>(in_vertex_num - 1) > (UINTPTR_MAX - begin - element_size) / stride)
        {
            return false;
        }
        ranges.push_back({array, begin, begin + (in_vertex_num - 1) * stride + element_size});
    }

    std::sort(ranges.begin(), ranges.end(), [](const ClientRange& a, const ClientRange& b)
    {
        return a.begin < b.begin;
    });

    const auto previous_buffer = m_fpe_state.state.current_bound_buffer;
    size_t group = 0;
    for (size_t first = 0; first < ranges.size(); ++group)
    {
        const auto begin = ranges[first].begin;
        auto end = ranges[first].end;
        size_t next = first + 1;
        while (next < ranges.size() && ranges[next].begin <= end)
        {
            end = std::max(end, ranges[next].end);
            ++next;
        }
        if (end - begin > static_cast<uintptr_t>(PTRDIFF_MAX))
        {
            glBindBuffer(GL_ARRAY_BUFFER, previous_buffer);
            return false;
        }
        if (group == m_fpe_vertex_buffers.size())
        {
            GLuint buffer = 0;
            glGenBuffers(1, &buffer);
            m_fpe_vertex_buffers.push_back(buffer);
        }
        const auto buffer = m_fpe_vertex_buffers[group];
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(end - begin),
                     reinterpret_cast<const void*>(begin), GL_DYNAMIC_DRAW);
        for (size_t i = first; i < next; ++i)
        {
            ranges[i].array->fpe_buffer = buffer;
            ranges[i].array->fpe_offset = ranges[i].begin - begin;
        }
        first = next;
    }
    glBindBuffer(GL_ARRAY_BUFFER, previous_buffer);
    return true;
}

bool OpenGL::GLCompatibilityManager::update_fpe_uniform_resources(uint32_t in_program)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
	bool result = false;
	
	auto program_iterator = m_program_id_to_program_state_map.find(in_program);
	vkgl_assert(program_iterator != m_program_id_to_program_state_map.end() );
	
	auto& program_state = program_iterator->second;
	auto& uniform_locations = program_state.uniform_locations;
    auto changed = [&](GLint location, const void* data, size_t bytes)
    {
        if (location == -1) return false;
        if (!program_state.fixed_function) return true;
        auto& previous = program_state.uniform_values[location];
        if (previous.size() == bytes && std::memcmp(previous.data(), data, bytes) == 0) return false;
        previous.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + bytes);
        return true;
    };
    auto glUniform1f = [&](GLint location, GLfloat value)
    {
        if (changed(location, &value, sizeof(value))) ::glUniform1f(location, value);
    };
    auto glUniform1i = [&](GLint location, GLint value)
    {
        if (changed(location, &value, sizeof(value))) ::glUniform1i(location, value);
    };
    auto glUniform3fv = [&](GLint location, GLsizei count, const GLfloat* value)
    {
        if (changed(location, value, count * 3 * sizeof(GLfloat))) ::glUniform3fv(location, count, value);
    };
    auto glUniform4fv = [&](GLint location, GLsizei count, const GLfloat* value)
    {
        if (changed(location, value, count * 4 * sizeof(GLfloat))) ::glUniform4fv(location, count, value);
    };
    auto glUniformMatrix3fv = [&](GLint location, GLsizei count, GLboolean transpose, const GLfloat* value)
    {
        if (changed(location, value, count * 9 * sizeof(GLfloat))) ::glUniformMatrix3fv(location, count, transpose, value);
    };
    auto glUniformMatrix4fv = [&](GLint location, GLsizei count, GLboolean transpose, const GLfloat* value)
    {
        if (changed(location, value, count * 16 * sizeof(GLfloat))) ::glUniformMatrix4fv(location, count, transpose, value);
    };

	
	
	auto& state = m_fpe_state.state;
	
	
	{
		
	// gl_ModelViewMatrix
		if (uniform_locations.gl_ModelViewMatrix != UINT_MAX)
        {
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewMatrix,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewMatrix)
        						);
        }
	
	// gl_ProjectionMatrix
		if (uniform_locations.gl_ProjectionMatrix != UINT_MAX)
        {
        	glUniformMatrix4fv(uniform_locations.gl_ProjectionMatrix,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ProjectionMatrix)
        						);
        }
	
	// gl_ModelViewProjectionMatrix
		if (uniform_locations.gl_ModelViewProjectionMatrix != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
        		auto& gl_ModelViewProjectionMatrix = m_fpe_state.matrices.gl_ModelViewProjectionMatrix;
        		
                gl_ModelViewProjectionMatrix = gl_ProjectionMatrix * gl_ModelViewMatrix;
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewProjectionMatrix,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewProjectionMatrix)
        						);
        }
	
	// gl_NormalMatrix
		if (uniform_locations.gl_NormalMatrix != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_NormalMatrix = m_fpe_state.matrices.gl_NormalMatrix;
        		
        		gl_NormalMatrix = glm::transpose(glm::inverse(gl_ModelViewMatrix) );
        	}
        	
            glUniformMatrix3fv(uniform_locations.gl_NormalMatrix,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_NormalMatrix)
        						);
        }
	
	// gl_ModelViewMatrixInverse
		if (uniform_locations.gl_ModelViewMatrixInverse != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_ModelViewMatrixInverse = m_fpe_state.matrices.gl_ModelViewMatrixInverse;
        		
        		gl_ModelViewMatrixInverse = glm::inverse(gl_ModelViewMatrix);
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewMatrixInverse,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewMatrixInverse)
        						);
        }
	
	// gl_ProjectionMatrixInverse
		if (uniform_locations.gl_ProjectionMatrixInverse != UINT_MAX)
        {
        	{
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
        		auto& gl_ProjectionMatrixInverse = m_fpe_state.matrices.gl_ProjectionMatrixInverse;
        		
        		gl_ProjectionMatrixInverse = glm::inverse(gl_ProjectionMatrix);
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ProjectionMatrixInverse,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ProjectionMatrixInverse)
        						);
        }
	
	// gl_ModelViewProjectionMatrixInverse
		if (uniform_locations.gl_ModelViewProjectionMatrixInverse != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
        		auto& gl_ModelViewProjectionMatrixInverse = m_fpe_state.matrices.gl_ModelViewProjectionMatrixInverse;
        		
                gl_ModelViewProjectionMatrixInverse = glm::inverse(gl_ProjectionMatrix * gl_ModelViewMatrix);
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewProjectionMatrixInverse,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewProjectionMatrixInverse)
        						);
        }
	
	// gl_ModelViewMatrixTranspose
		if (uniform_locations.gl_ModelViewMatrixTranspose != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
                auto& gl_ModelViewMatrixTranspose = m_fpe_state.matrices.gl_ModelViewMatrixTranspose;
        		
        		gl_ModelViewMatrixTranspose = glm::transpose(gl_ModelViewMatrix);
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewMatrixTranspose,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewMatrixTranspose)
        						);
        }
	
	// gl_ProjectionMatrixTranspose
		if (uniform_locations.gl_ProjectionMatrixTranspose != UINT_MAX)
        {
        	{
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
                auto& gl_ProjectionMatrixTranspose = m_fpe_state.matrices.gl_ProjectionMatrixTranspose;
        		
        		gl_ProjectionMatrixTranspose = glm::transpose(gl_ProjectionMatrix);
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ProjectionMatrixTranspose,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ProjectionMatrixTranspose)
        						);
        }
	
	// gl_ModelViewProjectionMatrixTranspose
		if (uniform_locations.gl_ModelViewProjectionMatrixTranspose != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
        		auto& gl_ModelViewProjectionMatrixTranspose = m_fpe_state.matrices.gl_ModelViewProjectionMatrixTranspose;
        		
                gl_ModelViewProjectionMatrixTranspose = glm::transpose(gl_ProjectionMatrix * gl_ModelViewMatrix);
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewProjectionMatrixTranspose,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewProjectionMatrixTranspose)
        						);
        }
	
	// gl_ModelViewMatrixInverseTranspose
		if (uniform_locations.gl_ModelViewMatrixInverseTranspose != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_ModelViewMatrixInverseTranspose = m_fpe_state.matrices.gl_ModelViewMatrixInverseTranspose;
        		
        		gl_ModelViewMatrixInverseTranspose = glm::transpose(glm::inverse(gl_ModelViewMatrix) );
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewMatrixInverseTranspose,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewMatrixInverseTranspose)
        						);
        }
	
	// gl_ProjectionMatrixInverseTranspose
		if (uniform_locations.gl_ProjectionMatrixInverseTranspose != UINT_MAX)
        {
        	{
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
        		auto& gl_ProjectionMatrixInverseTranspose = m_fpe_state.matrices.gl_ProjectionMatrixInverseTranspose;
        		
        		gl_ProjectionMatrixInverseTranspose = glm::transpose(glm::inverse(gl_ProjectionMatrix) );
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ProjectionMatrixInverseTranspose,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ProjectionMatrixInverseTranspose)
        						);
        }
	
	// gl_ModelViewProjectionMatrixInverseTranspose
		if (uniform_locations.gl_ModelViewProjectionMatrixInverseTranspose != UINT_MAX)
        {
        	{
        		auto& gl_ModelViewMatrix 		= m_fpe_state.matrices.gl_ModelViewMatrix;
        		auto& gl_ProjectionMatrix 			= m_fpe_state.matrices.gl_ProjectionMatrix;
        		auto& gl_ModelViewProjectionMatrixInverseTranspose = m_fpe_state.matrices.gl_ModelViewProjectionMatrixInverseTranspose;
        		
                gl_ModelViewProjectionMatrixInverseTranspose = glm::transpose(glm::inverse(gl_ProjectionMatrix * gl_ModelViewMatrix) );
        	}
        	
        	glUniformMatrix4fv(uniform_locations.gl_ModelViewProjectionMatrixInverseTranspose,
        						1,
        						false,
        						glm::value_ptr(m_fpe_state.matrices.gl_ModelViewProjectionMatrixInverseTranspose)
        						);
        }
	
	
    const OpenGL::PostLinkData* link = nullptr;
    auto upload_texture_matrices = [&](const std::vector<uint32_t>& locations, std::vector<glm::mat4>& matrices, int operation)
    {
        if (locations[0] == UINT_MAX) return;
        if (!link) m_object_managers_ptr->get_program_manager_ptr()->get_program_post_link_data_ptr(in_program, nullptr, &link);
        const auto count = std::min<size_t>(link->active_uniforms[locations[0]].size, matrices.size());
        for (size_t i = 0; operation && i < count; ++i)
        {
            auto matrix = m_fpe_state.matrices.gl_TextureMatrix[i];
            if (operation & 1) matrix = glm::inverse(matrix);
            if (operation & 2) matrix = glm::transpose(matrix);
            matrices[i] = matrix;
        }
        glUniformMatrix4fv(locations[0], count, GL_FALSE, glm::value_ptr(matrices[0]));
    };
    upload_texture_matrices(uniform_locations.gl_TextureMatrix, m_fpe_state.matrices.gl_TextureMatrix, 0);
    upload_texture_matrices(uniform_locations.gl_TextureMatrixInverse, m_fpe_state.matrices.gl_TextureMatrixInverse, 1);
    upload_texture_matrices(uniform_locations.gl_TextureMatrixTranspose, m_fpe_state.matrices.gl_TextureMatrixTranspose, 2);
    upload_texture_matrices(uniform_locations.gl_TextureMatrixInverseTranspose, m_fpe_state.matrices.gl_TextureMatrixInverseTranspose, 3);

	// gl_NormalScale
		if (state.rescale_normal_enabled == true &&
			uniform_locations.gl_NormalScale != UINT_MAX)
        {
        	glUniform1f(uniform_locations.gl_NormalScale,
                        1.0f / glm::length(glm::vec3(glm::transpose(glm::inverse(m_fpe_state.matrices.gl_ModelViewMatrix))[2]))
        				);
        }
		
		
		
		
	// gl_Fog
            if (state.fog_enabled)
    		{
    			{
    				m_fpe_state.fog.scale = 1.0f / (m_fpe_state.fog.end - m_fpe_state.fog.start);
    			}
    			
    			glUniform4fv(uniform_locations.gl_Fog.color,
    						1,
    						glm::value_ptr(m_fpe_state.fog.color)
    						);
    			glUniform1f(uniform_locations.gl_Fog.density,
    						m_fpe_state.fog.density
    						);
    			glUniform1f(uniform_locations.gl_Fog.start,
    						m_fpe_state.fog.start
    						);
    			glUniform1f(uniform_locations.gl_Fog.end,
    						m_fpe_state.fog.end
    						);
    			glUniform1f(uniform_locations.gl_Fog.scale,
    						m_fpe_state.fog.scale
    						);
    		}
	
	
	
    	if (state.lighting_enabled == true)
    	{
	// gl_FrontMaterial
            if (state.lighting_enabled)
    		{
    			glUniform4fv(uniform_locations.gl_FrontMaterial.emission,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_FrontMaterial.emission)
    						);
    			glUniform4fv(uniform_locations.gl_FrontMaterial.ambient,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_FrontMaterial.ambient)
    						);
    			glUniform4fv(uniform_locations.gl_FrontMaterial.diffuse,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_FrontMaterial.diffuse)
    						);
    			glUniform4fv(uniform_locations.gl_FrontMaterial.specular,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_FrontMaterial.specular)
    						);
    			glUniform1f(uniform_locations.gl_FrontMaterial.shininess,
    						m_fpe_state.light.gl_FrontMaterial.shininess
    						);
    		}
	
	// gl_BackMaterial
            if (state.lighting_enabled)
    		{
    			glUniform4fv(uniform_locations.gl_BackMaterial.emission,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_BackMaterial.emission)
    						);
    			glUniform4fv(uniform_locations.gl_BackMaterial.ambient,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_BackMaterial.ambient)
    						);
    			glUniform4fv(uniform_locations.gl_BackMaterial.diffuse,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_BackMaterial.diffuse)
    						);
    			glUniform4fv(uniform_locations.gl_BackMaterial.specular,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_BackMaterial.specular)
    						);
    			glUniform1f(uniform_locations.gl_BackMaterial.shininess,
    						m_fpe_state.light.gl_BackMaterial.shininess
    						);
    		}
	
	// gl_FrontLightModelProduct
    		if (uniform_locations.gl_FrontLightModelProduct.sceneColor != UINT_MAX)
    		{
    			{
    				auto& Acs = m_fpe_state.light.gl_LightModel.ambient;
    				auto& Acm = m_fpe_state.light.gl_FrontMaterial.ambient;
    				auto& Ecm = m_fpe_state.light.gl_FrontMaterial.emission;
    				auto& sceneColor = m_fpe_state.light.gl_FrontLightModelProduct.sceneColor;
    				
    				sceneColor = Ecm + Acm * Acs;
    			}
    			
    			glUniform4fv(uniform_locations.gl_FrontLightModelProduct.sceneColor,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_FrontLightModelProduct.sceneColor)
    						);
    		}
	
	// gl_BackLightModelProduct
    		if (uniform_locations.gl_BackLightModelProduct.sceneColor != UINT_MAX)
    		{
    			{
    				auto& Acs = m_fpe_state.light.gl_LightModel.ambient;
    				auto& Acm = m_fpe_state.light.gl_BackMaterial.ambient;
    				auto& Ecm = m_fpe_state.light.gl_BackMaterial.emission;
    				auto& sceneColor = m_fpe_state.light.gl_BackLightModelProduct.sceneColor;
    				
    				sceneColor = Ecm + Acm * Acs;
    			}
    			
    			glUniform4fv(uniform_locations.gl_BackLightModelProduct.sceneColor,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_BackLightModelProduct.sceneColor)
    						);
    		}
	
	// gl_LightModel
    		if (uniform_locations.gl_LightModel.ambient != UINT_MAX)
    		{
    			glUniform4fv(uniform_locations.gl_LightModel.ambient,
    						1,
    						glm::value_ptr(m_fpe_state.light.gl_LightModel.ambient)
    						);
    		}
	
	
	
	// gl_LightSource[]
        	for (int i = 0;
        			i < uniform_locations.gl_LightSource.size();
        			i++)
        	{
        		if (state.light_enabled[i] == true &&
        			uniform_locations.gl_LightSource[i].ambient != UINT_MAX)
        		{
        			{
        				m_fpe_state.light.gl_LightSource[i].spotCosCutoff = std::cos(m_fpe_state.light.gl_LightSource[i].spotCutoff);
        			}
        			
        			glUniform4fv(uniform_locations.gl_LightSource[i].ambient,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_LightSource[i].ambient)
        						);
        			glUniform4fv(uniform_locations.gl_LightSource[i].diffuse,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_LightSource[i].diffuse)
        						);
        			glUniform4fv(uniform_locations.gl_LightSource[i].specular,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_LightSource[i].specular)
        						);
        			glUniform4fv(uniform_locations.gl_LightSource[i].position,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_LightSource[i].position)
        						);
        			glUniform4fv(uniform_locations.gl_LightSource[i].halfVector,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_LightSource[i].halfVector)
        						);
        			glUniform3fv(uniform_locations.gl_LightSource[i].spotDirection,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_LightSource[i].spotDirection)
        						);
        			glUniform1f(uniform_locations.gl_LightSource[i].spotExponent,
        						m_fpe_state.light.gl_LightSource[i].spotExponent
        						);
        			glUniform1f(uniform_locations.gl_LightSource[i].spotCutoff,
        						m_fpe_state.light.gl_LightSource[i].spotCutoff
        						);
        			glUniform1f(uniform_locations.gl_LightSource[i].spotCosCutoff,
        						m_fpe_state.light.gl_LightSource[i].spotCosCutoff
        						);
        			glUniform1f(uniform_locations.gl_LightSource[i].constantAttenuation,
        						m_fpe_state.light.gl_LightSource[i].constantAttenuation
        						);
        			glUniform1f(uniform_locations.gl_LightSource[i].linearAttenuation,
        						m_fpe_state.light.gl_LightSource[i].linearAttenuation
        						);
        			glUniform1f(uniform_locations.gl_LightSource[i].quadraticAttenuation,
        						m_fpe_state.light.gl_LightSource[i].quadraticAttenuation
        						);
        		}
    		}
    	
    	
	// gl_FrontLightProduct[]
        	for (int i = 0;
        			i < uniform_locations.gl_FrontLightProduct.size();
    			i++)
        	{
        		if (state.light_enabled[i] == true &&
        			uniform_locations.gl_FrontLightProduct[i].ambient != UINT_MAX)
        		{
        			{
        				m_fpe_state.light.gl_FrontLightProduct[i].ambient = m_fpe_state.light.gl_FrontMaterial.ambient * m_fpe_state.light.gl_LightSource[i].ambient;
        				m_fpe_state.light.gl_FrontLightProduct[i].diffuse = m_fpe_state.light.gl_FrontMaterial.diffuse * m_fpe_state.light.gl_LightSource[i].diffuse;
        				m_fpe_state.light.gl_FrontLightProduct[i].specular = m_fpe_state.light.gl_FrontMaterial.specular * m_fpe_state.light.gl_LightSource[i].specular;
        			}
        			
        			glUniform4fv(uniform_locations.gl_FrontLightProduct[i].ambient,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_FrontLightProduct[i].ambient)
        						);
        			glUniform4fv(uniform_locations.gl_FrontLightProduct[i].diffuse,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_FrontLightProduct[i].diffuse)
        						);
        			glUniform4fv(uniform_locations.gl_FrontLightProduct[i].specular,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_FrontLightProduct[i].specular)
        						);
        		}
    		}
    	
	// gl_BackLightProduct[]
        	for (int i = 0;
        			i < uniform_locations.gl_BackLightProduct.size();
        			i++)
        	{
        		if (state.light_enabled[i] == true &&
        			uniform_locations.gl_BackLightProduct[i].ambient != UINT_MAX)
        		{
        			{
        				m_fpe_state.light.gl_BackLightProduct[i].ambient = m_fpe_state.light.gl_BackMaterial.ambient * m_fpe_state.light.gl_LightSource[i].ambient;
        				m_fpe_state.light.gl_BackLightProduct[i].diffuse = m_fpe_state.light.gl_BackMaterial.diffuse * m_fpe_state.light.gl_LightSource[i].diffuse;
        				m_fpe_state.light.gl_BackLightProduct[i].specular = m_fpe_state.light.gl_BackMaterial.specular * m_fpe_state.light.gl_LightSource[i].specular;
        			}
        			
        			glUniform4fv(uniform_locations.gl_BackLightProduct[i].ambient,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_BackLightProduct[i].ambient)
        						);
        			glUniform4fv(uniform_locations.gl_BackLightProduct[i].diffuse,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_BackLightProduct[i].diffuse)
        						);
        			glUniform4fv(uniform_locations.gl_BackLightProduct[i].specular,
        						1,
        						glm::value_ptr(m_fpe_state.light.gl_BackLightProduct[i].specular)
        						);
        		}
    		}
    	}
	
	
	
	
	// _gl_AlphaRef
		if (state.alpha_test_enabled == true &&
			uniform_locations._gl_AlphaRef != UINT_MAX)
        {
        	glUniform1f(uniform_locations._gl_AlphaRef,
        				m_fpe_state.alpha_test.alpha_ref
        				);
        }
	
    if (uniform_locations.gl_TextureEnvColor[0] != UINT_MAX)
    {
        if (!link) m_object_managers_ptr->get_program_manager_ptr()->get_program_post_link_data_ptr(in_program, nullptr, &link);
        const auto location = uniform_locations.gl_TextureEnvColor[0];
        const auto count = std::min<size_t>(link->active_uniforms[location].size, m_fpe_state.texture_env.texture_env_color.size());
        glUniform4fv(location, count, glm::value_ptr(m_fpe_state.texture_env.texture_env_color[0]));
    }

	// _gl_TexSampler[]
    	for (int i = 0;
    			i < uniform_locations._gl_TexSampler.size();
    			i++)
    	{
            if (uniform_locations._gl_TexSampler[i] != UINT_MAX)
    		{
    			glUniform1i(uniform_locations._gl_TexSampler[i],
    						i
    						);
    		}
		}
	
	
	
	
	}
	
	result = true;
	return result;
}

bool OpenGL::GLCompatibilityManager::begin_fpe_vao(uint32_t in_program)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
	bool result = false;
	
	auto program_iterator = m_program_id_to_program_state_map.find(in_program);
	vkgl_assert(program_iterator != m_program_id_to_program_state_map.end() );
	
	auto& program_state = program_iterator->second;
	auto& attribute_locations = program_state.attribute_locations;
    m_fpe_vao_bound = program_state.fixed_function;
    bool cached_arrays = false;
    const bool list_arrays = m_fpe_vao_bound && m_display_list_vaos != nullptr;
    if (m_fpe_vao_bound) {
        auto& vao = list_arrays ? (*m_display_list_vaos)[in_program] : m_fpe_vao;
        cached_arrays = list_arrays && vao != 0;
        if (vao == 0) OpenGL::vkglGenVertexArrays(1, &vao);
        OpenGL::vkglBindVertexArray(vao);
    }
    std::unordered_set<GLuint> enabled_attributes;
    auto glEnableVertexAttribArray = [&](GLuint location) {
        enabled_attributes.insert(location);
        if (!m_fpe_vao_bound || list_arrays || m_fpe_enabled_attributes.count(location) == 0)
            ::glEnableVertexAttribArray(location);
    };
    auto glDisableVertexAttribArray = [&](GLuint location) {
        if (!m_fpe_vao_bound || (!cached_arrays && list_arrays) || (!list_arrays && m_fpe_enabled_attributes.erase(location) != 0))
            ::glDisableVertexAttribArray(location);
    };

	
	

    auto& vertex_arrays = m_fpe_state.vertex_arrays;
    for (size_t i = 0; i < vertex_arrays.tex_coord_arrays.size(); ++i)
    {
        if (!vertex_arrays.tex_coord_arrays[i].enabled && attribute_locations.tex_coords[i] != UINT_MAX)
        {
            glDisableVertexAttribArray(attribute_locations.tex_coords[i]);
            glVertexAttrib4fv(attribute_locations.tex_coords[i], glm::value_ptr(m_fpe_state.current_tex_coords[i]));
        }
    }
    if (!vertex_arrays.normal_array.enabled && attribute_locations.normal != UINT_MAX)
    {
        glDisableVertexAttribArray(attribute_locations.normal);
        glVertexAttrib3fv(attribute_locations.normal, glm::value_ptr(m_fpe_state.current_normal));
    }
    if (!vertex_arrays.color_array.enabled && attribute_locations.color != UINT_MAX)
    {
        glDisableVertexAttribArray(attribute_locations.color);
        glVertexAttrib4fv(attribute_locations.color, glm::value_ptr(m_fpe_state.current_color));
    }
	
	
    if (!cached_arrays) {
    		const auto previous_current_bound_buffer = m_fpe_state.state.current_bound_buffer;
		
    		if (vertex_arrays.color_array.enabled == true &&
    			attribute_locations.color != UINT_MAX)
    		{
            	glBindBuffer(GL_ARRAY_BUFFER,
            				(vertex_arrays.color_array.bound_buffer != 0) ? vertex_arrays.color_array.bound_buffer
            															: vertex_arrays.color_array.fpe_buffer);
    			
    			glVertexAttribPointer(attribute_locations.color,
    								vertex_arrays.color_array.size,
    								vertex_arrays.color_array.type,
                                    vertex_arrays.color_array.type != GL_FLOAT && vertex_arrays.color_array.type != GL_DOUBLE,
    								vertex_arrays.color_array.stride,
                                    vertex_arrays.color_array.bound_buffer != 0 ? vertex_arrays.color_array.pointer
                                    : reinterpret_cast<const void*>(vertex_arrays.color_array.fpe_offset));
    			
    			glEnableVertexAttribArray(attribute_locations.color);
    		}
    	
    		if (vertex_arrays.vertex_array.enabled == true &&
    			attribute_locations.vertex != UINT_MAX)
    		{
            	glBindBuffer(GL_ARRAY_BUFFER,
            				(vertex_arrays.vertex_array.bound_buffer != 0) ? vertex_arrays.vertex_array.bound_buffer
            															: vertex_arrays.vertex_array.fpe_buffer);
    			
    			glVertexAttribPointer(attribute_locations.vertex,
    								vertex_arrays.vertex_array.size,
    								vertex_arrays.vertex_array.type,
    								GL_FALSE,
    								vertex_arrays.vertex_array.stride,
                                    vertex_arrays.vertex_array.bound_buffer != 0 ? vertex_arrays.vertex_array.pointer
                                    : reinterpret_cast<const void*>(vertex_arrays.vertex_array.fpe_offset));
    			
    			glEnableVertexAttribArray(attribute_locations.vertex);
    		}
    	
    		if (vertex_arrays.normal_array.enabled == true &&
    			attribute_locations.normal != UINT_MAX)
    		{
            	glBindBuffer(GL_ARRAY_BUFFER,
            				(vertex_arrays.normal_array.bound_buffer != 0) ? vertex_arrays.normal_array.bound_buffer
            															: vertex_arrays.normal_array.fpe_buffer);
    			
    			glVertexAttribPointer(attribute_locations.normal,
    								vertex_arrays.normal_array.size,
    								vertex_arrays.normal_array.type,
    								GL_FALSE,
    								vertex_arrays.normal_array.stride,
                                    vertex_arrays.normal_array.bound_buffer != 0 ? vertex_arrays.normal_array.pointer
                                    : reinterpret_cast<const void*>(vertex_arrays.normal_array.fpe_offset));
    			
    			glEnableVertexAttribArray(attribute_locations.normal);
    		}
    	
    		if (vertex_arrays.fog_coord_array.enabled == true &&
    			attribute_locations.fog_coord != UINT_MAX)
    		{
            	glBindBuffer(GL_ARRAY_BUFFER,
            				(vertex_arrays.fog_coord_array.bound_buffer != 0) ? vertex_arrays.fog_coord_array.bound_buffer
            															: vertex_arrays.fog_coord_array.fpe_buffer);
    			
    			glVertexAttribPointer(attribute_locations.fog_coord,
    								vertex_arrays.fog_coord_array.size,
    								vertex_arrays.fog_coord_array.type,
    								GL_FALSE,
    								vertex_arrays.fog_coord_array.stride,
                                    vertex_arrays.fog_coord_array.bound_buffer != 0 ? vertex_arrays.fog_coord_array.pointer
                                    : reinterpret_cast<const void*>(vertex_arrays.fog_coord_array.fpe_offset));
    			
    			glEnableVertexAttribArray(attribute_locations.fog_coord);
    		}
    	
    		if (vertex_arrays.secondary_color_array.enabled == true &&
    			attribute_locations.secondary_color != UINT_MAX)
    		{
            	glBindBuffer(GL_ARRAY_BUFFER,
            				(vertex_arrays.secondary_color_array.bound_buffer != 0) ? vertex_arrays.secondary_color_array.bound_buffer
            															: vertex_arrays.secondary_color_array.fpe_buffer);
    			
    			glVertexAttribPointer(attribute_locations.secondary_color,
    								vertex_arrays.secondary_color_array.size,
    								vertex_arrays.secondary_color_array.type,
    								GL_FALSE,
    								vertex_arrays.secondary_color_array.stride,
                                    vertex_arrays.secondary_color_array.bound_buffer != 0 ? vertex_arrays.secondary_color_array.pointer
                                    : reinterpret_cast<const void*>(vertex_arrays.secondary_color_array.fpe_offset));
    			
    			glEnableVertexAttribArray(attribute_locations.secondary_color);
    		}
    	
    	for (int i = 0;
    			i < vertex_arrays.tex_coord_arrays.size();
    			i++)
    	{
    		if (vertex_arrays.tex_coord_arrays[i].enabled == true &&
    			attribute_locations.tex_coords[i] != UINT_MAX)
    		{
            	glBindBuffer(GL_ARRAY_BUFFER,
            				(vertex_arrays.tex_coord_arrays[i].bound_buffer != 0) ? vertex_arrays.tex_coord_arrays[i].bound_buffer
            															: vertex_arrays.tex_coord_arrays[i].fpe_buffer);
    			
    			glVertexAttribPointer(attribute_locations.tex_coords[i],
    								vertex_arrays.tex_coord_arrays[i].size,
    								vertex_arrays.tex_coord_arrays[i].type,
    								GL_FALSE,
    								vertex_arrays.tex_coord_arrays[i].stride,
                                    vertex_arrays.tex_coord_arrays[i].bound_buffer != 0 ? vertex_arrays.tex_coord_arrays[i].pointer
                                    : reinterpret_cast<const void*>(vertex_arrays.tex_coord_arrays[i].fpe_offset));
    			
    			glEnableVertexAttribArray(attribute_locations.tex_coords[i]);
    		}
    	}
    	
    	glBindBuffer(GL_ARRAY_BUFFER,
    				previous_current_bound_buffer);
	}
	
	
    if (m_fpe_vao_bound && !list_arrays) {
        for (auto location : m_fpe_enabled_attributes)
            if (enabled_attributes.count(location) == 0) ::glDisableVertexAttribArray(location);
        m_fpe_enabled_attributes = std::move(enabled_attributes);
    }
	result = true;
	return result;
}

bool OpenGL::GLCompatibilityManager::end_fpe_vao(uint32_t in_program)
{
    FUN_ENTRY(DEBUG_DEPTH);
    if (m_fpe_vao_bound) {
        OpenGL::vkglBindVertexArray(m_fpe_state.state.current_bound_vao);
        m_fpe_vao_bound = false;
        return true;
    }

    
	bool result = false;
	
	auto program_iterator = m_program_id_to_program_state_map.find(in_program);
	vkgl_assert(program_iterator != m_program_id_to_program_state_map.end() );
	
	auto& program_state = program_iterator->second;
	auto& attribute_locations = program_state.attribute_locations;
	
	
	auto& vertex_arrays = m_fpe_state.vertex_arrays;
	
	
	{
    		if (vertex_arrays.color_array.enabled == true &&
    			attribute_locations.color != UINT_MAX)
    		{
    			glDisableVertexAttribArray(attribute_locations.color);
    		}
    	
    		if (vertex_arrays.vertex_array.enabled == true &&
    			attribute_locations.vertex != UINT_MAX)
    		{
    			glDisableVertexAttribArray(attribute_locations.vertex);
    		}
    	
    		if (vertex_arrays.normal_array.enabled == true &&
    			attribute_locations.normal != UINT_MAX)
    		{
    			glDisableVertexAttribArray(attribute_locations.normal);
    		}
    	
    		if (vertex_arrays.fog_coord_array.enabled == true &&
    			attribute_locations.fog_coord != UINT_MAX)
    		{
    			glDisableVertexAttribArray(attribute_locations.fog_coord);
    		}
    	
    		if (vertex_arrays.secondary_color_array.enabled == true &&
    			attribute_locations.secondary_color != UINT_MAX)
    		{
    			glDisableVertexAttribArray(attribute_locations.secondary_color);
    		}
    	
    	for (int i = 0;
    			i < vertex_arrays.tex_coord_arrays.size();
    			i++)
    	{
    		if (vertex_arrays.tex_coord_arrays[i].enabled == true &&
    			attribute_locations.tex_coords[i] != UINT_MAX)
    		{
    			glDisableVertexAttribArray(attribute_locations.tex_coords[i]);
    		}
    	}
	}
	
	
	result = true;
	return result;
}

bool OpenGL::GLCompatibilityManager::create_program_state(uint32_t in_program)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
	bool result = false;
	
	GLint max_lights = 0;
	GLint max_tex_coords = 0;
	glGetIntegerv(GL_MAX_LIGHTS, &max_lights);
	glGetIntegerv(GL_MAX_TEXTURE_COORDS, &max_tex_coords);
	
    const OpenGL::PostLinkData* post_link_data_ptr;
    
	{
    	auto gl_program_manager_ptr = m_object_managers_ptr->get_program_manager_ptr();
        vkgl_assert(gl_program_manager_ptr != nullptr);
        
        auto program_reference_ptr = gl_program_manager_ptr->acquire_current_latest_snapshot_reference(in_program);
        vkgl_assert(program_reference_ptr != nullptr);
        
        gl_program_manager_ptr->get_program_post_link_data_ptr(program_reference_ptr->get_payload().id,
        																&program_reference_ptr->get_payload().time_marker,
        																&post_link_data_ptr);
    	vkgl_assert(post_link_data_ptr != nullptr);
	}
	
	auto& active_attributes 						= post_link_data_ptr->active_attributes;
	auto& active_attribute_name_to_location_map = post_link_data_ptr->active_attribute_name_to_location_map;
	auto& active_uniforms 							= post_link_data_ptr->active_uniforms;
	auto& active_uniform_by_name_map 			= post_link_data_ptr->active_uniform_by_name_map;
	
	
	
	OpenGL::GLCompatibilityManager::FpeProgramState new_program_state;
	
	
	
	auto& attribute_locations = new_program_state.attribute_locations;
	auto& uniform_locations = new_program_state.uniform_locations;
	
	{
		// attribute
		{
    	    attribute_locations.tex_coords.resize(max_tex_coords, UINT_MAX);
    	}
    	
    	// uniform
    	{
        	uniform_locations.gl_TextureMatrix.resize				(max_tex_coords, UINT_MAX);
        	uniform_locations.gl_TextureMatrixInverse.resize		(max_tex_coords, UINT_MAX);
        	uniform_locations.gl_TextureMatrixTranspose.resize		(max_tex_coords, UINT_MAX);
        	uniform_locations.gl_TextureMatrixInverseTranspose.resize(max_tex_coords, UINT_MAX);
        	
        	uniform_locations.gl_LightSource.resize		(max_lights);
        	uniform_locations.gl_FrontLightProduct.resize(max_lights);
        	uniform_locations.gl_BackLightProduct.resize(max_lights);
        	
        	uniform_locations.gl_TextureEnvColor.resize(max_tex_coords, UINT_MAX);
        	uniform_locations._gl_TexSampler.resize(max_tex_coords, UINT_MAX);
		}
	}
	
	
	
	
	
	
	
	
	
	//// Attributes
	{
	
    		attribute_locations.color = active_attribute_name_to_location_map.find(std::string("gl_Color") ) != active_attribute_name_to_location_map.end() ?
    									active_attribute_name_to_location_map.at(std::string("gl_Color") ) : UINT_MAX;
    	
    		attribute_locations.normal = active_attribute_name_to_location_map.find(std::string("gl_Normal") ) != active_attribute_name_to_location_map.end() ?
    									active_attribute_name_to_location_map.at(std::string("gl_Normal") ) : UINT_MAX;
    	
    		attribute_locations.secondary_color = active_attribute_name_to_location_map.find(std::string("gl_SecondaryColor") ) != active_attribute_name_to_location_map.end() ?
    									active_attribute_name_to_location_map.at(std::string("gl_SecondaryColor") ) : UINT_MAX;
    	
    		attribute_locations.vertex = active_attribute_name_to_location_map.find(std::string("gl_Vertex") ) != active_attribute_name_to_location_map.end() ?
    									active_attribute_name_to_location_map.at(std::string("gl_Vertex") ) : UINT_MAX;
    	
    		attribute_locations.fog_coord = active_attribute_name_to_location_map.find(std::string("gl_FogCoord") ) != active_attribute_name_to_location_map.end() ?
    									active_attribute_name_to_location_map.at(std::string("gl_FogCoord") ) : UINT_MAX;
    	
    	for (int i = 0;
    			i < attribute_locations.tex_coords.size();
    			i++)
    	{
    		attribute_locations.tex_coords.at(i) = active_attribute_name_to_location_map.find(string_format("gl_MultiTexCoord%d", i) ) != active_attribute_name_to_location_map.end() ?
    									active_attribute_name_to_location_map.at(string_format("gl_MultiTexCoord%d", i) ) : UINT_MAX;
    	}
    	
	
	
	}
	
	
	
	
	
	
	

	//// Uniforms
	{
	
	// gl_ModelViewMatrix
		uniform_locations.gl_ModelViewMatrix = active_uniform_by_name_map.find(std::string("gl_ModelViewMatrix") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewMatrix") )->index : UINT_MAX;
	// gl_ProjectionMatrix
		uniform_locations.gl_ProjectionMatrix = active_uniform_by_name_map.find(std::string("gl_ProjectionMatrix") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ProjectionMatrix") )->index : UINT_MAX;
	// gl_ModelViewProjectionMatrix
		uniform_locations.gl_ModelViewProjectionMatrix = active_uniform_by_name_map.find(std::string("gl_ModelViewProjectionMatrix") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewProjectionMatrix") )->index : UINT_MAX;
	// gl_NormalMatrix
		uniform_locations.gl_NormalMatrix = active_uniform_by_name_map.find(std::string("gl_NormalMatrix") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_NormalMatrix") )->index : UINT_MAX;
	// gl_ModelViewMatrixInverse
		uniform_locations.gl_ModelViewMatrixInverse = active_uniform_by_name_map.find(std::string("gl_ModelViewMatrixInverse") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewMatrixInverse") )->index : UINT_MAX;
	// gl_ProjectionMatrixInverse
		uniform_locations.gl_ProjectionMatrixInverse = active_uniform_by_name_map.find(std::string("gl_ProjectionMatrixInverse") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ProjectionMatrixInverse") )->index : UINT_MAX;
	// gl_ModelViewProjectionMatrixInverse
		uniform_locations.gl_ModelViewProjectionMatrixInverse = active_uniform_by_name_map.find(std::string("gl_ModelViewProjectionMatrixInverse") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewProjectionMatrixInverse") )->index : UINT_MAX;
	// gl_ModelViewMatrixTranspose
		uniform_locations.gl_ModelViewMatrixTranspose = active_uniform_by_name_map.find(std::string("gl_ModelViewMatrixTranspose") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewMatrixTranspose") )->index : UINT_MAX;
	// gl_ProjectionMatrixTranspose
		uniform_locations.gl_ProjectionMatrixTranspose = active_uniform_by_name_map.find(std::string("gl_ProjectionMatrixTranspose") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ProjectionMatrixTranspose") )->index : UINT_MAX;
	// gl_ModelViewProjectionMatrixTranspose
		uniform_locations.gl_ModelViewProjectionMatrixTranspose = active_uniform_by_name_map.find(std::string("gl_ModelViewProjectionMatrixTranspose") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewProjectionMatrixTranspose") )->index : UINT_MAX;
	// gl_ModelViewMatrixInverseTranspose
		uniform_locations.gl_ModelViewMatrixInverseTranspose = active_uniform_by_name_map.find(std::string("gl_ModelViewMatrixInverseTranspose") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewMatrixInverseTranspose") )->index : UINT_MAX;
	// gl_ProjectionMatrixInverseTranspose
		uniform_locations.gl_ProjectionMatrixInverseTranspose = active_uniform_by_name_map.find(std::string("gl_ProjectionMatrixInverseTranspose") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ProjectionMatrixInverseTranspose") )->index : UINT_MAX;
	// gl_ModelViewProjectionMatrixInverseTranspose
		uniform_locations.gl_ModelViewProjectionMatrixInverseTranspose = active_uniform_by_name_map.find(std::string("gl_ModelViewProjectionMatrixInverseTranspose") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_ModelViewProjectionMatrixInverseTranspose") )->index : UINT_MAX;
	// gl_NormalScale
		uniform_locations.gl_NormalScale = active_uniform_by_name_map.find(std::string("gl_NormalScale") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_NormalScale") )->index : UINT_MAX;
	
	
	
	
	// gl_Fog
			uniform_locations.gl_Fog.color = active_uniform_by_name_map.find(std::string("gl_Fog.color") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_Fog.color") )->index : UINT_MAX;
			uniform_locations.gl_Fog.density = active_uniform_by_name_map.find(std::string("gl_Fog.density") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_Fog.density") )->index : UINT_MAX;
			uniform_locations.gl_Fog.start = active_uniform_by_name_map.find(std::string("gl_Fog.start") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_Fog.start") )->index : UINT_MAX;
			uniform_locations.gl_Fog.end = active_uniform_by_name_map.find(std::string("gl_Fog.end") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_Fog.end") )->index : UINT_MAX;
			uniform_locations.gl_Fog.scale = active_uniform_by_name_map.find(std::string("gl_Fog.scale") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_Fog.scale") )->index : UINT_MAX;
			
			
			
			
			
	// gl_FrontMaterial
			uniform_locations.gl_FrontMaterial.emission = active_uniform_by_name_map.find(std::string("gl_FrontMaterial.emission") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_FrontMaterial.emission") )->index : UINT_MAX;
			uniform_locations.gl_FrontMaterial.ambient = active_uniform_by_name_map.find(std::string("gl_FrontMaterial.ambient") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_FrontMaterial.ambient") )->index : UINT_MAX;
			uniform_locations.gl_FrontMaterial.diffuse = active_uniform_by_name_map.find(std::string("gl_FrontMaterial.diffuse") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_FrontMaterial.diffuse") )->index : UINT_MAX;
			uniform_locations.gl_FrontMaterial.specular = active_uniform_by_name_map.find(std::string("gl_FrontMaterial.specular") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_FrontMaterial.specular") )->index : UINT_MAX;
			uniform_locations.gl_FrontMaterial.shininess = active_uniform_by_name_map.find(std::string("gl_FrontMaterial.shininess") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_FrontMaterial.shininess") )->index : UINT_MAX;
	
	// gl_BackMaterial
			uniform_locations.gl_BackMaterial.emission = active_uniform_by_name_map.find(std::string("gl_BackMaterial.emission") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_BackMaterial.emission") )->index : UINT_MAX;
			uniform_locations.gl_BackMaterial.ambient = active_uniform_by_name_map.find(std::string("gl_BackMaterial.ambient") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_BackMaterial.ambient") )->index : UINT_MAX;
			uniform_locations.gl_BackMaterial.diffuse = active_uniform_by_name_map.find(std::string("gl_BackMaterial.diffuse") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_BackMaterial.diffuse") )->index : UINT_MAX;
			uniform_locations.gl_BackMaterial.specular = active_uniform_by_name_map.find(std::string("gl_BackMaterial.specular") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_BackMaterial.specular") )->index : UINT_MAX;
			uniform_locations.gl_BackMaterial.shininess = active_uniform_by_name_map.find(std::string("gl_BackMaterial.shininess") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("gl_BackMaterial.shininess") )->index : UINT_MAX;
	
	
	
	
	
	
	// gl_FrontLightModelProduct
			uniform_locations.gl_FrontLightModelProduct.sceneColor = active_uniform_by_name_map.find(std::string("gl_FrontLightModelProduct.sceneColor") ) != active_uniform_by_name_map.end() ?
															active_uniform_by_name_map.at(std::string("gl_FrontLightModelProduct.sceneColor") )->index : UINT_MAX;
	// gl_BackLightModelProduct
			uniform_locations.gl_BackLightModelProduct.sceneColor = active_uniform_by_name_map.find(std::string("gl_BackLightModelProduct.sceneColor") ) != active_uniform_by_name_map.end() ?
															active_uniform_by_name_map.at(std::string("gl_BackLightModelProduct.sceneColor") )->index : UINT_MAX;
	
	
	
	// gl_LightModel
			uniform_locations.gl_LightModel.ambient = active_uniform_by_name_map.find(std::string("gl_LightModel.ambient") ) != active_uniform_by_name_map.end() ?
															active_uniform_by_name_map.at(std::string("gl_LightModel.ambient") )->index : UINT_MAX;
	
	
	
	
	// gl_TextureMatrix[]
	{
		uniform_locations.gl_TextureMatrix.at(0) = active_uniform_by_name_map.find(std::string("gl_TextureMatrix") ) != active_uniform_by_name_map.end() ?
													active_uniform_by_name_map.at(std::string("gl_TextureMatrix") )->index : UINT_MAX;

	}
	
	// gl_TextureMatrixInverse[]
	{
		uniform_locations.gl_TextureMatrixInverse.at(0) = active_uniform_by_name_map.find(std::string("gl_TextureMatrixInverse") ) != active_uniform_by_name_map.end() ?
													active_uniform_by_name_map.at(std::string("gl_TextureMatrixInverse") )->index : UINT_MAX;

	}
	
	// gl_TextureMatrixTranspose[]
	{
		uniform_locations.gl_TextureMatrixTranspose.at(0) = active_uniform_by_name_map.find(std::string("gl_TextureMatrixTranspose") ) != active_uniform_by_name_map.end() ?
													active_uniform_by_name_map.at(std::string("gl_TextureMatrixTranspose") )->index : UINT_MAX;

	}
	
	// gl_TextureMatrixInverseTranspose[]
	{
		uniform_locations.gl_TextureMatrixInverseTranspose.at(0) = active_uniform_by_name_map.find(std::string("gl_TextureMatrixInverseTranspose") ) != active_uniform_by_name_map.end() ?
													active_uniform_by_name_map.at(std::string("gl_TextureMatrixInverseTranspose") )->index : UINT_MAX;

	}
	
	
	
	
	// gl_LightSource[]
	{
    	for (int i = 0;
    			i < uniform_locations.gl_LightSource.size();
    			i++)
    	{
    		uniform_locations.gl_LightSource[i].ambient = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].ambient", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].ambient", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].diffuse = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].diffuse", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].diffuse", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].specular = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].specular", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].specular", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].position = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].position", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].position", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].halfVector = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].halfVector", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].halfVector", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].spotDirection = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].spotDirection", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].spotDirection", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].spotExponent = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].spotExponent", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].spotExponent", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].spotCutoff = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].spotCutoff", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].spotCutoff", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].spotCosCutoff = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].spotCosCutoff", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].spotCosCutoff", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].constantAttenuation = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].constantAttenuation", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].constantAttenuation", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].linearAttenuation = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].linearAttenuation", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].linearAttenuation", i) )->index : UINT_MAX;
    		uniform_locations.gl_LightSource[i].quadraticAttenuation = active_uniform_by_name_map.find(string_format("gl_LightSource[%d].quadraticAttenuation", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_LightSource[%d].quadraticAttenuation", i) )->index : UINT_MAX;
    	}
	}
	
	
	// gl_FrontLightProduct[]
	{
    	for (int i = 0;
    			i < uniform_locations.gl_FrontLightProduct.size();
    			i++)
    	{
    		uniform_locations.gl_FrontLightProduct[i].ambient = active_uniform_by_name_map.find(string_format("gl_FrontLightProduct[%d].ambient", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_FrontLightProduct[%d].ambient", i) )->index : UINT_MAX;
    		uniform_locations.gl_FrontLightProduct[i].diffuse = active_uniform_by_name_map.find(string_format("gl_FrontLightProduct[%d].diffuse", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_FrontLightProduct[%d].diffuse", i) )->index : UINT_MAX;
    		uniform_locations.gl_FrontLightProduct[i].specular = active_uniform_by_name_map.find(string_format("gl_FrontLightProduct[%d].specular", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_FrontLightProduct[%d].specular", i) )->index : UINT_MAX;
    	}
	}
	
	
	// gl_BackLightProduct[]
	{
    	for (int i = 0;
    			i < uniform_locations.gl_BackLightProduct.size();
    			i++)
    	{
    		uniform_locations.gl_BackLightProduct[i].ambient = active_uniform_by_name_map.find(string_format("gl_BackLightProduct[%d].ambient", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_BackLightProduct[%d].ambient", i) )->index : UINT_MAX;
    		uniform_locations.gl_BackLightProduct[i].diffuse = active_uniform_by_name_map.find(string_format("gl_BackLightProduct[%d].diffuse", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_BackLightProduct[%d].diffuse", i) )->index : UINT_MAX;
    		uniform_locations.gl_BackLightProduct[i].specular = active_uniform_by_name_map.find(string_format("gl_BackLightProduct[%d].specular", i) ) != active_uniform_by_name_map.end() ?
    														active_uniform_by_name_map.at(string_format("gl_BackLightProduct[%d].specular", i) )->index : UINT_MAX;
    	}
	}
	
	
	
	
	// _gl_AlphaRef
		uniform_locations._gl_AlphaRef = active_uniform_by_name_map.find(std::string("_gl_AlphaRef") ) != active_uniform_by_name_map.end() ?
												active_uniform_by_name_map.at(std::string("_gl_AlphaRef") )->index : UINT_MAX;
	
	
	
	// gl_TextureEnvColor[]
	{
		uniform_locations.gl_TextureEnvColor.at(0) = active_uniform_by_name_map.find(std::string("gl_TextureEnvColor") ) != active_uniform_by_name_map.end() ?
													active_uniform_by_name_map.at(std::string("gl_TextureEnvColor") )->index : UINT_MAX;

	}
	
    for (int i = 0; i < max_tex_coords; ++i)
    {
        const auto name = string_format("_gl_TexSampler%d", i);
        const auto uniform = active_uniform_by_name_map.find(name);
        if (uniform != active_uniform_by_name_map.end())
            uniform_locations._gl_TexSampler[i] = uniform->second->index;
    }

	
	
	}
	
	/* All done. */
	
	m_program_id_to_program_state_map[in_program] = new_program_state;
	
	
	
	
	result = true;
	return result;
}

bool OpenGL::GLCompatibilityManager::delete_program_state(uint32_t in_program)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
	bool result = false;
	
	m_program_id_to_program_state_map.erase(in_program);
	
	result = true;
	return result;
}

OpenGL::FpeState::FpeVertexArrays::FpeClientArray* OpenGL::GLCompatibilityManager::get_fpe_client_array_ptr(uint32_t in_index)
{
	OpenGL::FpeState::FpeVertexArrays::FpeClientArray* result = nullptr;
	
	if (in_index >= 0 &&
		in_index < 7)
	{
		switch (in_index)
		{
			case 0:
			{
				result = &m_fpe_state.vertex_arrays.color_array;
				break;
			}
			case 1:
			{
				result = &m_fpe_state.vertex_arrays.edge_flag_array;
				break;
			}
			case 2:
			{
				result = &m_fpe_state.vertex_arrays.fog_coord_array;
				break;
			}
			case 3:
			{
				result = &m_fpe_state.vertex_arrays.index_array;
				break;
			}
			case 4:
			{
				result = &m_fpe_state.vertex_arrays.normal_array;
				break;
			}
			case 5:
			{
				result = &m_fpe_state.vertex_arrays.secondary_color_array;
				break;
			}
			case 6:
			{
				result = &m_fpe_state.vertex_arrays.vertex_array;
				break;
			}
		}
	}
	else
	{
		in_index -= 7;
		
		if (in_index >= 0 &&
			in_index < m_fpe_state.vertex_arrays.tex_coord_arrays.size() )
		{
			result = &m_fpe_state.vertex_arrays.tex_coord_arrays.at(in_index);
		}
	}
	
	return result;
	
}

std::string string_format(const std::string fmt_str, ...)
{
    size_t str_len = fmt_str.size();
    std::string str;

    va_list ap;
    va_start(ap, fmt_str);

    while (true) {
        str.resize(str_len);

        va_list copy;
        va_copy(copy, ap);
        const int final_n = vsnprintf(const_cast<char *>(str.data()), str_len, fmt_str.c_str(), copy);
        va_end(copy);

        if (final_n < 0 || final_n >= int(str_len))
            str_len += (std::abs)(final_n - int(str_len) + 1);
        else {
            str.resize(final_n);
            break;
        }
    }

    va_end(ap);

    return str;
}

GLuint OpenGL::GLCompatibilityManager::allocate_lists(GLsizei range)
{
    if (range <= 0) return 0;
    GLuint first = 1;
    for (const auto& entry : m_display_lists)
    {
        if (entry.first < first) continue;
        if (static_cast<uint64_t>(entry.first) - first >= static_cast<uint32_t>(range)) break;
        if (entry.first == UINT32_MAX) return 0;
        first = entry.first + 1;
    }
    if (static_cast<uint64_t>(first) + range - 1 > UINT32_MAX) return 0;
    for (uint32_t i = 0; i < static_cast<uint32_t>(range); ++i)
        m_display_lists.emplace(first + i, nullptr);
    return first;
}

void OpenGL::GLCompatibilityManager::delete_lists(GLuint first, GLsizei range)
{
    if (range <= 0) return;
    const uint64_t end = static_cast<uint64_t>(first) + range;
    auto it = m_display_lists.lower_bound(first);
    while (it != m_display_lists.end() && it->first < end) it = m_display_lists.erase(it);
}

bool OpenGL::GLCompatibilityManager::is_list(GLuint list) const
{
    const auto it = m_display_lists.find(list);
    return it != m_display_lists.end() && it->second != nullptr;
}

bool OpenGL::GLCompatibilityManager::begin_list(GLuint list, GLenum mode)
{
    if (list == 0 || m_compiling_list || (mode != GL_COMPILE && mode != GL_COMPILE_AND_EXECUTE)) return false;
    m_compiling_list = std::make_shared<DisplayList>();
    m_compiling_list_id = list;
    m_list_mode = mode;
    return true;
}

bool OpenGL::GLCompatibilityManager::end_list()
{
    if (!m_compiling_list) return false;
    m_display_lists[m_compiling_list_id] = std::move(m_compiling_list);
    m_compiling_list_id = 0;
    return true;
}

bool OpenGL::GLCompatibilityManager::is_compiling_list() const
{
    return m_compiling_list != nullptr && m_list_depth == 0;
}

bool OpenGL::GLCompatibilityManager::record_command(std::function<void()> command)
{
    if (!is_compiling_list()) return false;
    m_compiling_list->push_back(std::move(command));
    return m_list_mode == GL_COMPILE;
}

void OpenGL::GLCompatibilityManager::call_list(GLuint list)
{
    const auto it = m_display_lists.find(list);
    if (it == m_display_lists.end() || !it->second || m_list_depth >= 64) return;
    const auto commands = it->second;
    ++m_list_depth;
    for (const auto& command : *commands) command();
    --m_list_depth;
}

bool OpenGL::GLCompatibilityManager::record_draw_arrays(GLenum mode, GLint first, GLsizei count)
{
    if (!is_compiling_list()) return false;
    if (first < 0 || count <= 0) return m_list_mode == GL_COMPILE;
    struct CapturedArrays
    {
        FpeState::FpeVertexArrays arrays;
        std::vector<std::vector<uint8_t>> data;
        std::vector<GLuint> buffers;
        std::unordered_map<GLuint, GLuint> vaos;
        ~CapturedArrays()
        {
            for (const auto& entry : vaos) OpenGL::vkglDeleteVertexArrays(1, &entry.second);
            if (!buffers.empty()) glDeleteBuffers(static_cast<GLsizei>(buffers.size()), buffers.data());
        }
    };
    const auto previous_buffer = m_fpe_state.state.current_bound_buffer;
    auto captured = std::make_shared<CapturedArrays>();
    captured->arrays = m_fpe_state.vertex_arrays;
    for (uint32_t i = 0; i < 7 + m_fpe_state.vertex_arrays.tex_coord_arrays.size(); ++i)
    {
        const auto* array = get_fpe_client_array_ptr(i);
        if (!array->enabled) continue;
        const size_t element_size = array->size * Utils::get_n_bytes_for_vertex_attribute_array_type(
            Utils::get_vertex_attribute_array_type_for_gl_enum(array->type));
        const size_t stride = array->stride == 0 ? element_size : array->stride;
        const size_t bytes = (static_cast<size_t>(count) - 1) * stride + element_size;
        captured->data.emplace_back(bytes);
        const auto offset = reinterpret_cast<uintptr_t>(array->pointer) + static_cast<size_t>(first) * stride;
        if (array->bound_buffer != 0)
        {
            glBindBuffer(GL_ARRAY_BUFFER, array->bound_buffer);
            glGetBufferSubData(GL_ARRAY_BUFFER, offset, bytes, captured->data.back().data());
        }
        else
        {
            std::memcpy(captured->data.back().data(), reinterpret_cast<const void*>(offset), bytes);
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, previous_buffer);
    auto saved_arrays = std::move(m_fpe_state.vertex_arrays);
    m_fpe_state.vertex_arrays = captured->arrays;
    size_t data_index = 0;
    for (uint32_t i = 0; i < 7 + m_fpe_state.vertex_arrays.tex_coord_arrays.size(); ++i)
    {
        auto* array = get_fpe_client_array_ptr(i);
        if (!array->enabled) continue;
        array->bound_buffer = 0;
        array->pointer = captured->data[data_index++].data();
    }
    captured->arrays = std::move(m_fpe_state.vertex_arrays);
    m_fpe_state.vertex_arrays = std::move(saved_arrays);
    return record_command([this, captured, mode, count]()
    {
        auto saved = std::move(m_fpe_state.vertex_arrays);
        m_fpe_state.vertex_arrays = captured->arrays;
        if (captured->buffers.empty())
        {
            const auto previous = m_fpe_state.state.current_bound_buffer;
            size_t data_index = 0;
            for (uint32_t i = 0; i < 7 + m_fpe_state.vertex_arrays.tex_coord_arrays.size(); ++i)
            {
                auto* array = get_fpe_client_array_ptr(i);
                if (!array->enabled) continue;
                GLuint buffer = 0;
                glGenBuffers(1, &buffer);
                captured->buffers.push_back(buffer);
                glBindBuffer(GL_ARRAY_BUFFER, buffer);
                const auto& bytes = captured->data[data_index++];
                glBufferData(GL_ARRAY_BUFFER, bytes.size(), bytes.data(), GL_STATIC_DRAW);
                array->bound_buffer = buffer;
                array->pointer = nullptr;
            }
            glBindBuffer(GL_ARRAY_BUFFER, previous);
            captured->arrays = m_fpe_state.vertex_arrays;
            captured->data.clear();
        }
        auto* previous_vaos = m_display_list_vaos;
        m_display_list_vaos = &captured->vaos;
        glDrawArrays(mode, 0, count);
        m_display_list_vaos = previous_vaos;
        m_fpe_state.vertex_arrays = std::move(saved);
    });
}

void OpenGL::GLCompatibilityManager::push_matrix()
{
    auto* matrix = m_fpe_state.state.current_bound_matrix_ptr;
    m_matrix_stacks[matrix].push_back(*matrix);
}

bool OpenGL::GLCompatibilityManager::pop_matrix()
{
    auto* matrix = m_fpe_state.state.current_bound_matrix_ptr;
    auto& stack = m_matrix_stacks[matrix];
    if (stack.empty()) return false;
    *matrix = stack.back();
    stack.pop_back();
    return true;
}

void OpenGL::GLCompatibilityManager::draw_quad_arrays(GLint first, GLsizei count)
{
    if (count < 4) return;
    GLint previous = 0;
    if (!m_fpe_vao_bound) glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &previous);
    if (m_fpe_quad_buffer == 0) glGenBuffers(1, &m_fpe_quad_buffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m_fpe_quad_buffer);
    if (count > m_fpe_quad_vertices)
    {
        const auto vertices = static_cast<GLsizei>(std::min<int64_t>(
            std::max<int64_t>(count, std::max<int64_t>(4096, m_fpe_quad_vertices * int64_t(2))),
            INT_MAX / 6 * 4));
        std::vector<GLuint> indices;
        indices.reserve(static_cast<size_t>(vertices / 4) * 6);
        for (GLsizei i = 0; i + 3 < vertices; i += 4)
            indices.insert(indices.end(), {GLuint(i), GLuint(i + 1), GLuint(i + 2), GLuint(i), GLuint(i + 2), GLuint(i + 3)});
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, indices.size() * sizeof(GLuint), indices.data(), GL_STATIC_DRAW);
        m_fpe_quad_vertices = vertices;
    }
    OpenGL::vkglDrawElementsBaseVertex(GL_TRIANGLES, count / 4 * 6, GL_UNSIGNED_INT, nullptr, first);
    if (!m_fpe_vao_bound) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, previous);
}

bool OpenGL::GLCompatibilityManager::begin_immediate(GLenum mode)
{
    if (m_in_begin) return false;
    m_in_begin = true;
    m_immediate_mode = mode;
    m_immediate_vertices.clear();
    return true;
}

void OpenGL::GLCompatibilityManager::immediate_vertex(const glm::vec4& vertex)
{
    if (!m_in_begin) return;
    m_immediate_vertices.push_back({vertex, m_fpe_state.current_color, m_fpe_state.current_normal,
                                    m_fpe_state.current_tex_coords});
}

bool OpenGL::GLCompatibilityManager::end_immediate()
{
    if (!m_in_begin) return false;
    m_in_begin = false;
    if (m_immediate_vertices.empty()) return true;
    auto saved = std::move(m_fpe_state.vertex_arrays);
    m_fpe_state.vertex_arrays = FpeState::FpeVertexArrays();
    auto& arrays = m_fpe_state.vertex_arrays;
    const auto* vertex = m_immediate_vertices.data();
    auto set_array = [](FpeState::FpeVertexArrays::FpeClientArray& array, GLint size, const void* pointer)
    {
        array.enabled = true;
        array.size = size;
        array.type = GL_FLOAT;
        array.stride = sizeof(ImmediateVertex);
        array.pointer = pointer;
    };
    set_array(arrays.vertex_array, 4, &vertex->position);
    set_array(arrays.color_array, 4, &vertex->color);
    set_array(arrays.normal_array, 3, &vertex->normal);
    arrays.tex_coord_arrays.resize(saved.tex_coord_arrays.size());
    for (size_t i = 0; i < arrays.tex_coord_arrays.size(); ++i)
        set_array(arrays.tex_coord_arrays[i], 4, &vertex->tex_coords[i]);
    ++m_list_depth;
    glDrawArrays(m_immediate_mode, 0, static_cast<GLsizei>(m_immediate_vertices.size()));
    --m_list_depth;
    m_fpe_state.vertex_arrays = std::move(saved);
    return true;
}

bool OpenGL::GLCompatibilityManager::get_parameter(GLenum name, GLdouble* values, uint32_t& count) const
{
    const GLfloat* data = nullptr;
    count = 1;
    switch (name)
    {
        case GL_MODELVIEW_MATRIX: data = glm::value_ptr(m_fpe_state.matrices.gl_ModelViewMatrix); count = 16; break;
        case GL_PROJECTION_MATRIX: data = glm::value_ptr(m_fpe_state.matrices.gl_ProjectionMatrix); count = 16; break;
        case GL_TEXTURE_MATRIX: data = glm::value_ptr(m_fpe_state.matrices.gl_TextureMatrix[m_fpe_state.state.current_active_texture_unit]); count = 16; break;
        case GL_CURRENT_COLOR: data = glm::value_ptr(m_fpe_state.current_color); count = 4; break;
        case GL_CURRENT_NORMAL: data = glm::value_ptr(m_fpe_state.current_normal); count = 3; break;
        case GL_CURRENT_TEXTURE_COORDS: data = glm::value_ptr(m_fpe_state.current_tex_coords[m_fpe_state.state.current_active_texture_unit]); count = 4; break;
        case GL_SHADE_MODEL: values[0] = shade_model; return true;
        case GL_MATRIX_MODE:
            values[0] = m_fpe_state.state.current_bound_matrix_ptr == &m_fpe_state.matrices.gl_ModelViewMatrix ? GL_MODELVIEW :
                m_fpe_state.state.current_bound_matrix_ptr == &m_fpe_state.matrices.gl_ProjectionMatrix ? GL_PROJECTION : GL_TEXTURE;
            return true;
        default: return false;
    }
    for (uint32_t i = 0; i < count; ++i) values[i] = data[i];
    return true;
}
