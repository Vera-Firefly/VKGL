/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#ifndef VKGL_GL_TEXTURE_MANAGER_H
#define VKGL_GL_TEXTURE_MANAGER_H

#include "OpenGL/frontend/gl_object_manager.h"

namespace OpenGL
{
    typedef std::unique_ptr<GLTextureManager> GLTextureManagerUniquePtr;

    class GLTextureManager : public GLObjectManager<GLTextureReference, GLTextureReferenceUniquePtr>
    {
    public:
        /* Public functions */

        static GLTextureManagerUniquePtr create(const IGLLimits* in_limits_ptr);

        void get_texture_level_parameter(const GLuint&                       in_id,
                                         const int32_t&                      in_level,
                                         const OpenGL::TextureLevelProperty& in_pname,
                                         const OpenGL::GetSetArgumentType&   in_arg_type,
                                         void*                               out_params_ptr) const;
        void get_texture_parameter      (const GLuint&                       in_id,
                                         const OpenGL::TextureProperty&      in_property,
                                         const OpenGL::GetSetArgumentType&   in_arg_type,
                                         void*                               out_arg_value_ptr) const;
		bool get_texture_target			(const GLuint&                     in_id,
										OpenGL::TextureTarget*		out_target_ptr,
                                        const OpenGL::TimeMarker* in_time_marker_ptr = nullptr) const;
        bool get_texture_state_ptr		(const GLuint&                     in_id,
                                  		const OpenGL::TimeMarker*         in_opt_time_marker_ptr,
                                  		const OpenGL::TextureState**       out_state_ptr) const;
        bool get_texture_mip_state_ptr(const GLuint&                     in_id,
                                  		const OpenGL::TimeMarker*         in_opt_time_marker_ptr,
                                  		uint32_t*         					out_n_layers_ptr,
                                        const std::vector<TextureMipStateUniquePtr>** out_states_ptr, uint32_t in_layer = UINT32_MAX) const;
        void set_texture_parameter      (const GLuint&                       in_id,
                                         const OpenGL::TextureProperty&      in_property,
                                         const OpenGL::GetSetArgumentType&   in_arg_type,
                                         const void*                         in_arg_value_ptr);
        void set_texture_mip_properties (const GLuint&                       in_id,
                                         const int32_t&                      in_level,
                                         const OpenGL::InternalFormat&       in_internalformat,
                                         const uint32_t&                     in_width,
                                         const uint32_t&                     in_height,
                                         const uint32_t&                     in_depth,
                                         const int32_t&                      in_border,
                                         const uint32_t&                     in_n_samples,
                                         const bool&                         in_fixed_sample_locations, uint32_t in_layer = 0);

        ErrorCode generate_samplers(GLsizei count, GLuint* ids);
        ErrorCode delete_samplers(GLsizei count, const GLuint* ids);
        bool is_sampler(GLuint id) const;
        ErrorCode bind_sampler(GLuint unit, GLuint id);
        GLuint get_bound_sampler(GLuint unit) const;
        std::shared_ptr<const TextureState> capture_sampler(GLuint unit) const;
        ErrorCode sampler_parameter(GLuint id, GLenum pname, GetSetArgumentType type, void* values, bool write);

        void set_texture_buffer(GLuint texture, InternalFormat format, GLBufferReferenceUniquePtr buffer);
        void get_texture_buffer(GLuint texture, const TimeMarker* time, const GLBufferReference** buffer, InternalFormat* format) const;

        void on_texture_bound_to_target(const GLuint&                in_id,
                                        const OpenGL::TextureTarget& in_target);

        ~GLTextureManager();

    protected:
        /* Protected functions */
        std::unique_ptr<void, std::function<void(void*)> > clone_internal_data_object (const void* in_ptr,
                                                                                       const bool& in_convert_from_proxy_to_nonproxy) final;
        void                                               copy_internal_data_object  (const void* in_src_ptr,
                                                                                       void*       in_dst_ptr)                        final;
        std::unique_ptr<void, std::function<void(void*)> > create_internal_data_object()                                              final;

    private:
        /* Private type definitions */

        typedef uint32_t                              LayerIndex;
        typedef std::vector<TextureMipStateUniquePtr> Mips;
        typedef std::unique_ptr<Mips>                 MipsUniquePtr;

        typedef struct Texture
        {
            std::map<LayerIndex, MipsUniquePtr> layer_data;
            TextureStateUniquePtr               state_ptr;
            OpenGL::TextureTarget               texture_target;
            GLBufferReferenceUniquePtr buffer_reference;
            InternalFormat buffer_format = InternalFormat::Unknown;

            void set_from_texture_ptr(const Texture* in_texture_ptr);

            Texture           ();
            Texture           (const Texture& in_texture);
            Texture& operator=(const Texture& in_texture);
        } Texture;

        /* Private functions */

        GLTextureManager(const IGLLimits* in_limits_ptr);

        const Texture* get_texture_ptr(const GLuint&             in_id,
                                       const OpenGL::TimeMarker* in_opt_time_marker_ptr) const;
        Texture*       get_texture_ptr(const GLuint&             in_id,
                                       const OpenGL::TimeMarker* in_opt_time_marker_ptr);

        std::unordered_map<GLuint, std::shared_ptr<const TextureState>> m_samplers;
        std::unordered_map<GLuint, GLuint> m_sampler_bindings;
        GLuint m_next_sampler = 1;

        /* Private variables */
        const IGLLimits* const                                                  m_limits_ptr;
        std::unordered_map<OpenGL::TextureProperty, OpenGL::GetSetArgumentType> m_property_to_base_type;
    };
}
#endif /* VKGL_GL_TEXTURE_MANAGER_H */
