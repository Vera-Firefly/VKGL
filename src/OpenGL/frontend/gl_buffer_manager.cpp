/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#include "Common/macros.h"
#include "OpenGL/converters.h"
#include "OpenGL/frontend/gl_buffer_manager.h"
#include "OpenGL/frontend/gl_reference.h"
#include "OpenGL/utils_enum.h"


OpenGL::GLBufferManager::GLBufferManager()
    :GLObjectManager(1,    /* in_first_valid_nondefault_id */
                     true) /* in_expose_default_object     */
{
	FUN_ENTRY(DEBUG_DEPTH);
	
    /*  Stub */
}

OpenGL::GLBufferManager::~GLBufferManager()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    /* Stub - everything is handled by the base class. */
}

std::unique_ptr<void, std::function<void(void*)> > OpenGL::GLBufferManager::clone_internal_data_object(const void* in_ptr,
                                                                                                       const bool& in_convert_from_proxy_to_nonproxy)
{
    std::unique_ptr<void, std::function<void(void*)> > result_ptr(nullptr,
                                                                  [](void* in_ptr){delete reinterpret_cast<Buffer*>(in_ptr); });

    /* NOTE: Proxy->non-proxy conversion has no meaning for GL buffers, as we only cache buffer state properties,
     *       not actual object references */
    ANVIL_REDUNDANT_ARGUMENT_CONST(in_convert_from_proxy_to_nonproxy);

    result_ptr.reset(
        new Buffer(*reinterpret_cast<const Buffer*>(in_ptr) )
    );
    vkgl_assert(result_ptr != nullptr);

    return result_ptr;
}

void OpenGL::GLBufferManager::copy_internal_data_object(const void* in_src_ptr,
                                                        void*       in_dst_ptr)
{
    *reinterpret_cast<Buffer*>(in_dst_ptr) = *reinterpret_cast<const Buffer*>(in_src_ptr);
}

OpenGL::GLBufferManagerUniquePtr OpenGL::GLBufferManager::create()
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    OpenGL::GLBufferManagerUniquePtr result_ptr;

    result_ptr.reset(new GLBufferManager() );

    if (result_ptr == nullptr)
    {
        vkgl_assert(result_ptr != nullptr);

        goto end;
    }

    if (!result_ptr->init() )
    {
        vkgl_assert_fail();

        result_ptr.reset();
    }

end:
    return result_ptr;
}

std::unique_ptr<void, std::function<void(void*)> > OpenGL::GLBufferManager::create_internal_data_object()
{
    std::unique_ptr<void, std::function<void(void*)> > result_ptr(nullptr,
                                                                  [](void* in_ptr){delete reinterpret_cast<Buffer*>(in_ptr); });

    result_ptr.reset(
        new Buffer()
    );

    vkgl_assert(result_ptr != nullptr);
    return result_ptr;
}

void* OpenGL::GLBufferManager::get_buffer_map_pointer(const GLuint&             in_id,
                                                      const OpenGL::TimeMarker* in_opt_time_marker_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto  buffer_ptr = get_buffer_ptr(in_id,
                                      in_opt_time_marker_ptr);
    void* result_ptr = nullptr;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        result_ptr = buffer_ptr->state.map_pointer;
    }

    return result_ptr;
}

const OpenGL::GLBufferManager::Buffer* OpenGL::GLBufferManager::get_buffer_ptr(const GLuint&             in_id,
                                                                               const OpenGL::TimeMarker* in_opt_time_marker_ptr) const
{
    return reinterpret_cast<const OpenGL::GLBufferManager::Buffer*>(get_internal_object_props_ptr(in_id,
                                                                                                  in_opt_time_marker_ptr) );
}

OpenGL::GLBufferManager::Buffer* OpenGL::GLBufferManager::get_buffer_ptr(const GLuint&             in_id,
                                                                         const OpenGL::TimeMarker* in_opt_time_marker_ptr)
{
    return reinterpret_cast<OpenGL::GLBufferManager::Buffer*>(get_internal_object_props_ptr(in_id,
                                                                                            in_opt_time_marker_ptr) );
}

size_t OpenGL::GLBufferManager::get_buffer_size(const GLuint&             in_id,
                                                const OpenGL::TimeMarker* in_opt_time_marker_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto   buffer_ptr = get_buffer_ptr(in_id,
                                       in_opt_time_marker_ptr);
    size_t result     = 0;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        result = static_cast<size_t>(buffer_ptr->state.size);
    }

    return result;
}

void OpenGL::GLBufferManager::get_buffer_property(const GLuint&                     in_id,
                                                  const OpenGL::TimeMarker*         in_opt_time_marker_ptr,
                                                  const OpenGL::BufferProperty&     in_pname,
                                                  const OpenGL::GetSetArgumentType& in_arg_type,
                                                  const uint32_t&                   in_n_args,
                                                  void*                             out_result_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    const auto* buffer = get_buffer_ptr(in_id, in_opt_time_marker_ptr);
    if (!buffer || !out_result_ptr || in_n_args != 1) return;
    int64_t value = 0;
    switch (in_pname)
    {
        case BufferProperty::Buffer_Access: value = Utils::get_gl_enum_for_buffer_access(buffer->state.access); break;
        case BufferProperty::Buffer_Access_Flags: value = buffer->state.map_flags; break;
        case BufferProperty::Buffer_Map_Length: value = buffer->state.map_size; break;
        case BufferProperty::Buffer_Map_Offset: value = buffer->state.map_start_offset; break;
        case BufferProperty::Buffer_Mapped: value = buffer->state.mapped; break;
        case BufferProperty::Buffer_Size: value = buffer->state.size; break;
        case BufferProperty::Buffer_Usage: value = Utils::get_gl_enum_for_buffer_usage(buffer->state.usage); break;
        default: return;
    }
    if (in_arg_type == GetSetArgumentType::Int64) *static_cast<int64_t*>(out_result_ptr) = value;
    else if (in_arg_type == GetSetArgumentType::Int) *static_cast<int32_t*>(out_result_ptr) = static_cast<int32_t>(std::min<int64_t>(value, INT32_MAX));
    else if (in_arg_type == GetSetArgumentType::Unsigned_Int) *static_cast<uint32_t*>(out_result_ptr) = static_cast<uint32_t>(value);
}

void OpenGL::GLBufferManager::set_mapping(GLuint id, void* pointer, uint64_t offset,
                                          uint64_t length, BufferAccess access, GLbitfield flags)
{
    auto* buffer = get_buffer_ptr(id, nullptr);
    if (!buffer) return;
    buffer->state.map_pointer = pointer;
    buffer->state.mapped = pointer != nullptr;
    buffer->state.map_start_offset = pointer ? offset : 0;
    buffer->state.map_size = pointer ? length : 0;
    buffer->state.access = access;
    buffer->state.map_flags = flags;
    update_last_modified_time(id);
}

bool OpenGL::GLBufferManager::get_buffer_state_ptr(const GLuint&                     in_id,
                                                   const OpenGL::TimeMarker*         in_opt_time_marker_ptr,
                                                   const OpenGL::BufferState**       out_state_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto buffer_ptr = get_buffer_ptr(in_id,
                                     in_opt_time_marker_ptr);
    bool result     = false;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        *out_state_ptr = &buffer_ptr->state;
        result         = true;
    }

    return result;
}

OpenGL::BufferUsage OpenGL::GLBufferManager::get_buffer_usage(const GLuint&             in_id,
                                                              const OpenGL::TimeMarker* in_opt_time_marker_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto                buffer_ptr = get_buffer_ptr(in_id,
                                                    in_opt_time_marker_ptr);
    OpenGL::BufferUsage result     = OpenGL::BufferUsage::Unknown;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        result = buffer_ptr->state.usage;
    }

    return result;
}

bool OpenGL::GLBufferManager::get_buffer_used_buffer_targets(const GLuint&                in_id,
                                                             const OpenGL::TimeMarker*    in_opt_time_marker_ptr,
                                                             uint32_t*                    out_n_result_targets_ptr,
                                                             const OpenGL::BufferTarget** out_result_targets_ptr_ptr) const
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto buffer_ptr = get_buffer_ptr(in_id,
                                     in_opt_time_marker_ptr);
    bool result     = false;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        const uint32_t n_buffer_targets_used = static_cast<uint32_t>(buffer_ptr->state.buffer_targets_used.size() );

        *out_n_result_targets_ptr   = n_buffer_targets_used;
        *out_result_targets_ptr_ptr = (n_buffer_targets_used != 0) ? &buffer_ptr->state.buffer_targets_used.at(0)
                                                                   : nullptr;

        result = true;
    }

    return result;
}

void OpenGL::GLBufferManager::on_buffer_bound_to_buffer_target(const GLuint&               in_id,
                                                               const OpenGL::BufferTarget& in_target)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto buffer_ptr = get_buffer_ptr(in_id,
                                     nullptr); /* in_opt_time_marker_ptr */
    bool result     = false;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        if (std::find(buffer_ptr->state.buffer_targets_used.begin(),
                      buffer_ptr->state.buffer_targets_used.end  (),
                      in_target) == buffer_ptr->state.buffer_targets_used.end() )
        {
            buffer_ptr->state.buffer_targets_used.push_back(in_target);

            update_last_modified_time(in_id);
        }
    }
}

bool OpenGL::GLBufferManager::set_buffer_store_size(const GLuint& in_id,
                                                    const size_t& in_size)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto buffer_ptr = get_buffer_ptr(in_id,
                                     nullptr); /* in_opt_time_marker_ptr */
    bool result     = false;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        if (buffer_ptr->state.size != in_size)
        {
            buffer_ptr->state.size = in_size;

            update_last_modified_time(in_id);
        }

        result = true;
    }

    return result;
}

bool OpenGL::GLBufferManager::set_buffer_usage(const GLuint&              in_id,
                                               const OpenGL::BufferUsage& in_usage)
{
    FUN_ENTRY(DEBUG_DEPTH);
    
    auto buffer_ptr = get_buffer_ptr(in_id,
                                     nullptr); /* in_opt_time_marker_ptr */
    bool result     = false;

    vkgl_assert(buffer_ptr != nullptr);
    if (buffer_ptr != nullptr)
    {
        if (buffer_ptr->state.usage != in_usage)
        {
            buffer_ptr->state.usage = in_usage;

            update_last_modified_time(in_id);
        }

        result = true;
    }

    return result;
}
