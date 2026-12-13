/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#ifndef VKGL_GL_OBJECT_MANAGER_H
#define VKGL_GL_OBJECT_MANAGER_H

#include "Common/macros.h"
#include "OpenGL/frontend/gl_reference.h"
#include "OpenGL/frontend/snapshot_manager.h"
#include "OpenGL/namespace.h"
#include <map>


namespace OpenGL
{
    template<typename ObjectReferenceType,
             typename ObjectReferenceUniquePtrType>
    class GLObjectManager : public IGLObjectManager<ObjectReferenceUniquePtrType>,
                            public IStateSnapshotAccessors
    {
    public:
        /* IGLObjectManager interface */
        ObjectReferenceUniquePtrType get_default_object_reference() const final
        {
            /* Default object NEVER goes out of scope. Hence, we wrap a raw ptr to the pre-baked reference and make
             * sure the destructor never gets called.
             */
            vkgl_assert(m_expose_default_object);

            return ObjectReferenceUniquePtrType(m_default_object_reference_ptr.get(),
                                                [](ObjectReferenceType*){ /* Stub */});
        }

        bool is_object_deleted(const GLuint& in_id) const final
        {
            return get_object_status(in_id) == Status::Deleted_References_Pending;
        }

        /* Public functions */

        bool has_object(const GLuint& in_id) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return is_id_valid(in_id);
        }

        void set_deletion_callback(std::function<void(GLuint, TimeMarker)> callback)
        {
            m_deletion_callback = std::move(callback);
        }

        bool delete_ids(const uint32_t& in_n_ids,
                        const GLuint*   in_ids_ptr)
        {
            bool result = false;

            {
                auto lock = std::unique_lock<std::mutex>(m_mutex);

                for (uint32_t n_id = 0;
                              n_id < in_n_ids;
                            ++n_id)
                {
                    const auto& current_id = in_ids_ptr[n_id];

                    if (current_id  == 0      &&
                        m_releasing == false)
                    {
                        continue;
                    }

                    if (!is_id_valid(current_id) )
                    {
                        continue;
                    }

                    /* Only destroy the object *IF* there are no remaining active references. Otherwise, assign
                     * a corresponding status to the object and leave it alone.
                     */
                    if (!m_object_ptrs.at(current_id)->snapshot_manager_ptr ||
                        m_object_ptrs.at(current_id)->snapshot_manager_ptr->get_n_references(true /* include_tot_snapshot_references */) == 0)
                    {
                        delete_object(current_id);
                    }
                    else
                    {
                        #if defined(_DEBUG)
                        {
                            const auto object_status = get_object_status(current_id);

                            vkgl_assert(object_status == Status::Alive              ||
                                        object_status == Status::Created_Not_Bound)
                        }
                        #endif

                        set_object_status(current_id,
                                          Status::Deleted_References_Pending);
                    }
                }
            }

            result = true;
            return result;
        }

        bool generate_ids(const uint32_t& in_n_ids,
                          GLuint*         out_ids_ptr)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            bool result = false;

            m_id_manager_ptr->allocate(in_n_ids,
                                       out_ids_ptr);

            for (uint32_t n_id = 0;
                          n_id < in_n_ids;
                        ++n_id)
            {
                const auto& current_id = out_ids_ptr[n_id];

                if (!insert_object(current_id) )
                {
                    vkgl_assert_fail();

                    goto end;
                }
            }

            result = true;
        end:
            return result;
        }

        bool is_alive_id(const GLuint& in_id) const
        {
            bool result = false;

            {
                std::unique_lock<std::mutex> lock    (m_mutex);
                const bool                   is_valid(is_id_valid(in_id) );

                if (is_valid                                  &&
                    get_object_status(in_id) == Status::Alive)
                {
                    result = true;
                }
            }

            return result;
        }

        bool mark_id_as_alive(const GLuint& in_id)
        {
            bool result = false;

            {
                std::unique_lock<std::mutex> lock(m_mutex);
                const auto                   object_status(get_object_status(in_id) );

                if (object_status == Status::Created_Not_Bound)
                {
                    get_general_object_props_ptr(in_id)->initialize_snapshot();
                    set_object_status(in_id,
                                      Status::Alive);
                	result = true;
                }
                else if (object_status == Status::Alive)
                {
                	result = true;
                }
                else
                {
                	result = false;
                }
            }

            return result;
        }

        OpenGL::TimeMarker get_object_creation_time(const GLuint& in_id) const
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto         props_ptr = get_general_object_props_ptr(in_id);
            OpenGL::TimeMarker result;

            if (props_ptr != nullptr)
            {
                result = props_ptr->creation_time;
            }

            return result;
        }

        ObjectReferenceUniquePtrType acquire_always_latest_snapshot_reference (const GLuint& in_id)
        {
            ObjectReferenceUniquePtrType result_ptr;

            result_ptr = acquire_reference(in_id,
                                           OpenGL::LATEST_SNAPSHOT_AVAILABLE);

            vkgl_assert(result_ptr != nullptr);

            return result_ptr;
        }

        ObjectReferenceUniquePtrType acquire_current_latest_snapshot_reference(const GLuint& in_id)
        {
            /* NOTE: Must only be called from rendering context's thread */
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto object = m_object_ptrs.find(in_id);
            vkgl_assert(object != m_object_ptrs.end());
            if (object == m_object_ptrs.end())
                return ObjectReferenceUniquePtrType(nullptr, std::default_delete<ObjectReferenceType>());

            auto& props = *object->second;
            props.initialize_snapshot();
            return props.snapshot_manager_ptr->acquire_reference(OpenGL::GLPayload(
                in_id, props.snapshot_manager_ptr->get_last_modified_time(), props.creation_time));
        }

        std::shared_ptr<ObjectReferenceType> acquire_shared_latest_snapshot_reference(const GLuint& id)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto object = m_object_ptrs.find(id);
            vkgl_assert(object != m_object_ptrs.end());
            if (object == m_object_ptrs.end()) return {};
            auto& props = *object->second;
            props.initialize_snapshot();
            return props.snapshot_manager_ptr->acquire_shared_reference(OpenGL::GLPayload(
                id, props.snapshot_manager_ptr->get_last_modified_time(), props.creation_time));
        }

        virtual ~GLObjectManager()
        {
            m_releasing = true;

            if (m_expose_default_object)
            {
                m_default_object_reference_ptr.reset();
            }
            else
            {
                vkgl_assert(m_default_object_reference_ptr == nullptr);
            }
        }

    protected:
        /* Protected type definitions */

        enum class Status
        {
            Created_Not_Bound,
            Alive,
            Deleted_References_Pending,

            Unknown
        };

        typedef struct GeneralObjectProps
        {
            OpenGL::TimeMarker                                                                                              creation_time;
            GLuint                                                                                                          id;
            std::unique_ptr<OpenGL::SnapshotManager<ObjectReferenceType, ObjectReferenceUniquePtrType, OpenGL::GLPayload> > snapshot_manager_ptr;
            Status                                                                                                          status;
            IStateSnapshotAccessors* accessors;
            std::function<void()> on_references_deleted;

            GeneralObjectProps(IStateSnapshotAccessors* in_state_snapshot_accessors_ptr,
                               const GLuint&            in_id,
                               std::function<void()>    in_on_all_references_deleted_func,
                               bool                     defer_initialization)
            {
                creation_time = std::chrono::high_resolution_clock::now();
                id            = in_id;
                status        = Status::Created_Not_Bound;
                accessors = in_state_snapshot_accessors_ptr;
                on_references_deleted = std::move(in_on_all_references_deleted_func);
                if (!defer_initialization) initialize_snapshot();
            }

            void initialize_snapshot()
            {
                if (snapshot_manager_ptr) return;
                snapshot_manager_ptr.reset(
                    new SnapshotManager<ObjectReferenceType, ObjectReferenceUniquePtrType, GLPayload>(id, accessors,
                        creation_time, on_references_deleted)
                );
            }
        } GeneralObjectProps;

        /* Protected functions */

        GLObjectManager(const GLuint& in_first_valid_nondefault_id,
                        const bool&   in_expose_default_object,
                        bool          in_defer_initialization = false)
            :m_expose_default_object    (in_expose_default_object),
             m_first_valid_nondefault_id(in_first_valid_nondefault_id),
             m_releasing                (false),
             m_defer_initialization      (in_defer_initialization)
        {
            /*  Stub */
        }

        ObjectReferenceUniquePtrType acquire_reference(const GLuint&             in_id,
                                                       const OpenGL::TimeMarker& in_time_marker)
        {
            ObjectReferenceUniquePtrType result_ptr(nullptr,
                                                    std::default_delete<ObjectReferenceType>() );

            {
                std::unique_lock<std::mutex> lock      (m_mutex);
                GeneralObjectProps*                 object_ptr(nullptr);
                auto                         object_iterator(m_object_ptrs.find(in_id) );
                
                if (object_iterator != m_object_ptrs.end() )
                {
                	object_ptr = object_iterator->second.get();
                }

                vkgl_assert(object_ptr != nullptr);
                if (object_ptr != nullptr)
                {
                    object_ptr->initialize_snapshot();
                    #if defined(_DEBUG)
                    {
                        const auto& object_status = object_ptr->status;
    
                        vkgl_assert(object_status != Status::Unknown);
                        vkgl_assert(object_status != Status::Deleted_References_Pending ||
                                    object_ptr->snapshot_manager_ptr->get_n_references(true) > 0);
                    }
                    #endif

                    result_ptr = object_ptr->snapshot_manager_ptr->acquire_reference(
                        OpenGL::GLPayload(in_id,
                                          in_time_marker,
                                          object_ptr->creation_time) );
    
                }
                
                if (result_ptr == nullptr)
                {
                    vkgl_assert(result_ptr != nullptr);

                    goto end;
                }
            }

        end:
            return result_ptr;
        }

        const GeneralObjectProps* get_general_object_props_ptr (const GLuint& in_id) const
        {
            std::lock_guard<std::mutex> registry_lock(m_registry_mutex);
            GeneralObjectProps* result_ptr     = nullptr;
            const auto          object_iterator = m_object_ptrs.find(in_id);
vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
vkgl_printf("in_id = %d", in_id);
vkgl_printf("m_object_ptrs.size() = %d", m_object_ptrs.size() );
vkgl_printf("&m_object_ptrs = %p", &m_object_ptrs);
vkgl_printf("this = %p", this);
{
	for (auto& current_object : m_object_ptrs)
	{
		vkgl_printf("current_object.first = %d", current_object.first);
	}
}
            vkgl_assert(object_iterator != m_object_ptrs.end() );
            if (object_iterator != m_object_ptrs.end() )
            {
                result_ptr = object_iterator->second.get();
            }

            return result_ptr;
        }

        const void* get_internal_object_props_ptr(const GLuint&             in_id,
                                                  const OpenGL::TimeMarker* in_opt_time_marker_ptr) const
        {
            const auto  props_ptr  = get_general_object_props_ptr(in_id);
            const void* result_ptr = nullptr;

            if (props_ptr != nullptr)
            {
                const OpenGL::TimeMarker time_marker = (in_opt_time_marker_ptr == nullptr)                                                                 ? props_ptr->snapshot_manager_ptr->get_last_modified_time()
                                                     : (in_opt_time_marker_ptr != nullptr && *in_opt_time_marker_ptr == OpenGL::LATEST_SNAPSHOT_AVAILABLE) ? props_ptr->snapshot_manager_ptr->get_last_modified_time()
                                                     : *in_opt_time_marker_ptr;

                result_ptr = props_ptr->snapshot_manager_ptr->get_readonly_snapshot(time_marker,
                                                                                    false /* in_proxy_references_permitted */);
            }

            return result_ptr;
        }

        void* get_internal_object_props_ptr(const GLuint&             in_id,
                                            const OpenGL::TimeMarker* in_opt_time_marker_ptr)
        {
            const auto props_ptr  = get_general_object_props_ptr(in_id);
            void*      result_ptr = nullptr;

            if (props_ptr != nullptr)
            {
                const OpenGL::TimeMarker time_marker = (in_opt_time_marker_ptr == nullptr)                                                                 ? props_ptr->snapshot_manager_ptr->get_last_modified_time()
                                                     : (in_opt_time_marker_ptr != nullptr && *in_opt_time_marker_ptr == OpenGL::LATEST_SNAPSHOT_AVAILABLE) ? props_ptr->snapshot_manager_ptr->get_last_modified_time()
                                                     : *in_opt_time_marker_ptr;

                /* NOTE: This function must ONLY be called for potential update purposes. State updates can only be performed
                 *       against ToT state snapshots.
                 */
                vkgl_assert(time_marker == props_ptr->snapshot_manager_ptr->get_last_modified_time() );

                result_ptr = props_ptr->snapshot_manager_ptr->get_rw_tot_snapshot();
            }

            return result_ptr;
        }

        bool init()
        {
            bool result = false;

            m_id_manager_ptr.reset(
                new OpenGL::Namespace(m_first_valid_nondefault_id)
            );

            if (m_id_manager_ptr == nullptr)
            {
                vkgl_assert(m_id_manager_ptr != nullptr);

                goto end;
            }

            m_object_ptrs.clear();
            
            if (m_expose_default_object)
            {
                vkgl_assert(m_first_valid_nondefault_id != 0);

                /* Instantiate the default object. .*/
                result = insert_object(0 /* in_id */);
                vkgl_assert(result);

                /* ..and bake a reference to the default object. It's going to live until the manager goes out of scope. */
                m_default_object_reference_ptr = acquire_always_latest_snapshot_reference(0 /* in_id */);

                if (m_default_object_reference_ptr == nullptr)
                {
                    vkgl_assert(m_default_object_reference_ptr != nullptr);

                    result = false;
                    goto end;
                }
            }

            result = true;
        end:
            return result;
        }

        virtual void on_object_deleted(const GLuint&) {}
        std::function<void(GLuint, TimeMarker)> m_deletion_callback;

        bool update_last_modified_time(const GLuint& in_id)
        {
            bool result     = false;
            auto object_ptr = get_general_object_props_ptr(in_id);

            if (object_ptr != nullptr)
            {
                object_ptr->snapshot_manager_ptr->update_last_modified_time();

                result = true;
            }

            return result;
        }

        /* Protected variables */
        OpenGL::NamespaceUniquePtr m_id_manager_ptr;

        ObjectReferenceUniquePtrType m_default_object_reference_ptr;
        const bool                   m_expose_default_object;
        const GLuint                 m_first_valid_nondefault_id;
        mutable std::mutex           m_mutex;
        bool                         m_releasing;

    private:

        /* Private functions */

        bool delete_object(const GLuint& in_id)
        {
            bool       result          = false;
            const auto object_iterator = m_object_ptrs.find(in_id);

            vkgl_assert(object_iterator != m_object_ptrs.end() );
            if (object_iterator != m_object_ptrs.end() )
            {
                const auto snapshot_manager = object_iterator->second->snapshot_manager_ptr.get();
                const auto n_nontot_references = snapshot_manager ? snapshot_manager->get_n_references(false) : 0;
                const auto n_snapshots = snapshot_manager ? snapshot_manager->get_n_snapshots() : 0;

                vkgl_assert((n_snapshots == 0)                             ||
                            (n_snapshots == 1 && n_nontot_references == 0) );

                on_object_deleted(in_id);
                if (m_deletion_callback && in_id != 0)
                    m_deletion_callback(in_id, object_iterator->second->creation_time);
                std::unique_ptr<GeneralObjectProps> retired;
                {
                    std::lock_guard<std::mutex> registry_lock(m_registry_mutex);
                    retired = std::move(object_iterator->second);
                    m_object_ptrs.erase(object_iterator);
                }
                // Keep the name reserved while queued commands/snapshots still
                // reference the deleted object. Otherwise insert_object collides
                // with its pending descriptor on the next glGen* call.
                if (in_id != 0) m_id_manager_ptr->release(1, &in_id);

                result = true;
            }

            return result;
        }

        Status get_object_status(const GLuint& in_id) const
        {
            const auto object_ptr = get_general_object_props_ptr(in_id);
            Status     result     = Status::Unknown;

            if (object_ptr != nullptr)
            {
                result = object_ptr->status;
            }

            return result;
        }

        bool insert_object(const GLuint& in_id)
        {
            bool       result          = false;
            const auto object_iterator = m_object_ptrs.find(in_id);

            /* TODO: This assertion check will trigger when:
             *
             * 1. Frontend creates an object.
             * 2. Frontend schedules ops operating on the object for execution in the backend.
             * 3. Frontend immediately destroys an object.
             *
             * Need to move about-to-be-destroyed object descriptors with pending references to a separate map.
             */
            vkgl_assert(object_iterator == m_object_ptrs.end() );
            if (object_iterator == m_object_ptrs.end() )
            {
                std::unique_ptr<GeneralObjectProps> new_object_ptr;

                new_object_ptr.reset(
                    new GeneralObjectProps(dynamic_cast<IStateSnapshotAccessors*>(this),
                                           in_id,
                                           std::bind(&OpenGL::GLObjectManager<ObjectReferenceType, ObjectReferenceUniquePtrType>::on_all_snapshot_references_deleted,
                                                     this,
                                                     in_id),
                                           m_defer_initialization)
                );

                vkgl_assert(new_object_ptr != nullptr);

                {
                    std::lock_guard<std::mutex> registry_lock(m_registry_mutex);
                    m_object_ptrs[in_id] = std::move(new_object_ptr);
                }
                result               = true;
            }

            return result;
        }

        bool is_id_valid(const GLuint& in_id) const
        {
            const auto object_iterator = m_object_ptrs.find(in_id);

            return (object_iterator != m_object_ptrs.end() );
        }

        void on_all_snapshot_references_deleted(GLuint in_id)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            /* If the object has been destroyed AND there are no more dangling refernces, destroy
             * the container. Otherwise, retain it.
             */
            const auto status = get_object_status(in_id);

            if (status == Status::Deleted_References_Pending &&
                get_general_object_props_ptr(in_id)->snapshot_manager_ptr->get_n_references(true) == 0)
            {
                delete_object(in_id);
            }
        }

        bool set_object_status(const GLuint& in_id,
                               const Status& in_new_status)
        {
            bool result     = false;
            auto object_ptr = get_general_object_props_ptr(in_id);

            if (object_ptr != nullptr)
            {
                object_ptr->status = in_new_status;

                result = true;
            }

            return result;
        }

        GeneralObjectProps* get_general_object_props_ptr(const GLuint& in_id)
        {
            std::lock_guard<std::mutex> registry_lock(m_registry_mutex);
            GeneralObjectProps* result_ptr     = nullptr;
            const auto          object_iterator = m_object_ptrs.find(in_id);
vkgl_printf("line = %d file = %s", __LINE__, __FILE__);
vkgl_printf("in_id = %d", in_id);
vkgl_printf("m_object_ptrs.size() = %d", m_object_ptrs.size() );
vkgl_printf("&m_object_ptrs = %p", &m_object_ptrs);
vkgl_printf("this = %p", this);
{
	for (auto& current_object : m_object_ptrs)
	{
		vkgl_printf("current_object.first = %d", current_object.first);
	}
}
            vkgl_assert(object_iterator != m_object_ptrs.end() );
            if (object_iterator != m_object_ptrs.end() )
            {
                result_ptr = object_iterator->second.get();
            }

            return result_ptr;
        }

        /* Private variables */
        std::unordered_map<GLuint, std::unique_ptr<GeneralObjectProps> > m_object_ptrs;
        mutable std::mutex m_registry_mutex;
        const bool m_defer_initialization;

        friend ObjectReferenceType;
    };
}
#endif /* VKGL_GL_OBJECT_MANAGER_H */
