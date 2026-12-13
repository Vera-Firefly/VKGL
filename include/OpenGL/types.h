/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#ifndef VKGL_TYPES_H
#define VKGL_TYPES_H

#define GL_GLEXT_PROTOTYPES

#include "Khronos/GL/gl.h"
#include <cstdint>
#include <chrono>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#define VKGL_APIENTRY KHRONOS_APIENTRY

#include "Common/types.h"
#include "OpenGL/types_enums.h"
#include "OpenGL/backend/vk_reference.h"
#include "OpenGL/frontend/gl_reference.h"

namespace OpenGL
{
    /* Forward declarations */
    class  Context;
    class  SyncObject;
    struct DispatchTable;
    class  GLBufferManager;
    class  GLFramebufferManager;
    class  GLLimits;
    class  GLProgramManager;
    class  GLRenderbufferManager;
    class  GLShaderManager;
    class  GLStateManager;
    class  GLTextureManager;
    class  GLVAOManager;
    class  GLCompatibilityManager;
    class  IGLLimits;
    class  ThreadPool;
    class  VKBackend;
    class  VKBufferManager;
    class  VKFormatManager;
    class  VKFramebufferManager;
    class  VKFrameGraph;
    class  VKGFXPipelineManager;
    class  VKRenderpassManager;
    class  VKImageManager;
    class  VKScheduler;
    class  VKSPIRVManager;
    class  VKSwapchainManager;

    typedef GLBufferReference::ReferenceUniquePtr       GLBufferReferenceUniquePtr;
    typedef GLContextStateReference::ReferenceUniquePtr GLContextStateReferenceUniquePtr;
    typedef GLFramebufferReference::ReferenceUniquePtr  GLFramebufferReferenceUniquePtr;
    typedef GLRenderbufferReference::ReferenceUniquePtr GLRenderbufferReferenceUniquePtr;
    typedef GLShaderReference::ReferenceUniquePtr       GLShaderReferenceUniquePtr;
    typedef GLTextureReference::ReferenceUniquePtr      GLTextureReferenceUniquePtr;
    typedef GLVAOReference::ReferenceUniquePtr          GLVAOReferenceUniquePtr;
    typedef std::unique_ptr<ThreadPool>                                                              ThreadPoolUniquePtr;
    typedef std::unique_ptr<VKBackend>                                                               VKBackendUniquePtr;
    typedef VKBufferReference::ReferenceUniquePtr       VKBufferReferenceUniquePtr;
    typedef std::unique_ptr<VKFramebufferManager>                                                    VKFramebufferManagerUniquePtr;
    typedef std::unique_ptr<VKFrameGraph,            std::function<void(VKFrameGraph*)> >            VKFrameGraphUniquePtr;
    typedef std::unique_ptr<VKGFXPipelineManager>                                                    VKGFXPipelineManagerUniquePtr;
    typedef std::unique_ptr<VKRenderpassManager>                                                     VKRenderpassManagerUniquePtr;
    typedef std::unique_ptr<VKImageManager>                                                     VKImageManagerUniquePtr;
    typedef VKImageReference::ReferenceUniquePtr       VKImageReferenceUniquePtr;
    typedef std::unique_ptr<VKScheduler>                                                             VKSchedulerUniquePtr;
    typedef std::unique_ptr<VKSPIRVManager>                                                          VKSPIRVManagerUniquePtr;
    typedef VKSwapchainReference::ReferenceUniquePtr    VKSwapchainReferenceUniquePtr;

    typedef uint32_t SPIRVBlobID;

    typedef struct FpeState FpeState;
    
    typedef struct UniformResource UniformResource;
    
    typedef struct PropertyData
    {
        const void*                data_ptr;
        uint32_t                   n_components;
        OpenGL::GetSetArgumentType type;

        PropertyData(const OpenGL::GetSetArgumentType& in_type,
                     const uint32_t&                   in_n_components,
                     const void*                       in_data_ptr)
            :data_ptr    (in_data_ptr),
             n_components(in_n_components),
             type        (in_type)
        {
            /* Stub */
        }
    } PropertyData;

    typedef struct IndexedPropertyData
    {
        std::vector<const void*>   data_ptrs;
        uint32_t                   n_components;
        OpenGL::GetSetArgumentType type;

        IndexedPropertyData()
            :n_components(UINT32_MAX),
             type        (OpenGL::GetSetArgumentType::Unknown)
        {
            /* Stub */
        }

        IndexedPropertyData(const OpenGL::GetSetArgumentType& in_type,
                            const uint32_t&                   in_n_components,
                            const std::vector<const void*>&   in_data_ptrs)
            :data_ptrs   (in_data_ptrs),
             n_components(in_n_components),
             type        (in_type)
        {
            /* Stub */
        }
    } IndexedPropertyData;

    typedef std::unordered_map<OpenGL::ContextProperty, IndexedPropertyData> IndexedPropertyToArgumentTypeMap;
    typedef std::unordered_map<OpenGL::ContextProperty, PropertyData>        PropertyToArgumentTypeMap;
}

#include "OpenGL/types_typedefs.h"
#include "OpenGL/types_structs.h"
#include "OpenGL/types_interfaces.h"

#endif /* VKGL_TYPES_H */
