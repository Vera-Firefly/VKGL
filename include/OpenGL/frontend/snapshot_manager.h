/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#ifndef VKGL_SNAPSHOT_MANAGER_H
#define VKGL_SNAPSHOT_MANAGER_H

#include "OpenGL/types.h"
#include <map>
#include <algorithm>
#include <iterator>

namespace OpenGL
{
    template<typename ObjectReferenceType,
             typename ObjectReferenceUniquePtrType,
             typename PayloadType>
    class SnapshotManager
    {
    public:
        /* Public functions */
        SnapshotManager(const GLuint&             in_object_id,
                        IStateSnapshotAccessors*  in_state_snapshot_accesors_ptr,
                        const OpenGL::TimeMarker& in_start_time_marker,
                        std::function<void()>     in_on_all_references_deleted_func,
                        bool in_defer_nonproxy = false)
            :m_last_modified_time            (in_start_time_marker),
             m_object_id                     (in_object_id),
             m_on_all_references_deleted_func(in_on_all_references_deleted_func),
             m_state_snapshot_accesors_ptr   (in_state_snapshot_accesors_ptr),
             m_defer_nonproxy                (in_defer_nonproxy)
        {
            StateSnapshotUniquePtr new_snapshot_ptr(new StateSnapshot(),
                                                    std::default_delete<StateSnapshot>() );

            vkgl_assert(new_snapshot_ptr != nullptr);

            /* Create a base snapshot. */
            new_snapshot_ptr->internal_data_proxy_ptr = m_state_snapshot_accesors_ptr->create_internal_data_object();
            vkgl_assert(new_snapshot_ptr->internal_data_proxy_ptr != nullptr);

            if (!m_defer_nonproxy)
                new_snapshot_ptr->internal_data_nonproxy_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(new_snapshot_ptr->internal_data_proxy_ptr.get(),
                                                                                                                     true /* in_convert_from_proxy_to_nonproxy */);
            vkgl_assert(m_defer_nonproxy || new_snapshot_ptr->internal_data_nonproxy_ptr != nullptr);

            /* Create a scratch version of the base snapshot. The scratch clone will be used for potential update
             * operations requested by inheriting buffers. Please see get_internal_object_props_ptr() (non-const version)
             * and update_last_modified_time() for more details.
             */
            m_scratch_snapshot_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(new_snapshot_ptr->internal_data_proxy_ptr.get(),
                                                                                               false /* in_convert_from_proxy_to_nonproxy */);

            vkgl_assert(m_scratch_snapshot_ptr != nullptr);

            /* Stash the base snapshot. */
            m_snapshots[m_last_modified_time] = std::move(new_snapshot_ptr);
            
        }

        ObjectReferenceUniquePtrType capture_resolved_reference()
        {
            return capture_resolved_reference(m_state_snapshot_accesors_ptr->clone_internal_data_object(
                m_scratch_snapshot_ptr.get(), true));
        }

        ObjectReferenceUniquePtrType capture_resolved_reference(std::unique_ptr<void, std::function<void(void*)>> data)
        {
            auto snapshot = std::make_unique<StateSnapshot>();
            snapshot->internal_data_nonproxy_ptr = std::move(data);
            StateSnapshotUniquePtr retired_snapshot;
            ObjectReferenceUniquePtrType reference;
            OpenGL::TimeMarker timestamp;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                timestamp = std::max(std::chrono::high_resolution_clock::now(),
                    m_last_modified_time + OpenGL::TimeMarker::duration(1));
                auto previous = m_snapshots.find(m_last_modified_time);
                if (previous != m_snapshots.end() && previous->second->reference_count == 0) {
                    retired_snapshot = std::move(previous->second);
                    m_snapshots.erase(previous);
                }
                auto* captured = snapshot.get();
                m_snapshots.emplace_hint(m_snapshots.end(), timestamp, std::move(snapshot));
                m_last_modified_time = timestamp;
                reference = acquire_reference_locked(PayloadType{timestamp}, captured);
            }
            return reference;
        }

        ObjectReferenceUniquePtrType acquire_reference(const PayloadType& in_payload)
        {
            return acquire_reference(in_payload, nullptr);
        }

        std::shared_ptr<ObjectReferenceType> acquire_shared_reference(const PayloadType& payload)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            vkgl_assert(payload.time_marker != OpenGL::LATEST_SNAPSHOT_AVAILABLE);
            auto entry = payload.time_marker == m_last_modified_time
                ? std::prev(m_snapshots.end()) : m_snapshots.find(payload.time_marker);
            vkgl_assert(entry != m_snapshots.end());
            if (entry == m_snapshots.end()) return {};
            auto* snapshot = entry->second.get();
            auto reference = snapshot->shared_reference.lock();
            if (!reference) {
                reference = std::shared_ptr<ObjectReferenceType>(acquire_reference_locked(payload, snapshot));
                snapshot->shared_reference = reference;
            }
            return reference;
        }

        const OpenGL::TimeMarker& get_last_modified_time() const
        {
            return m_last_modified_time;
        }

        uint32_t get_n_references(const bool& in_include_tot_snapshot_references) const
        {
            auto     lock   = std::unique_lock<std::mutex>(m_mutex);
            uint32_t result = m_snapshot_reference_count;

            if (in_include_tot_snapshot_references)
            {
                result += m_tot_snapshot_reference_count;
            }

            return result;
        }

        uint32_t get_n_snapshots () const
        {
            return static_cast<uint32_t>(m_snapshots.size() );
        }

        const void* get_readonly_snapshot(const OpenGL::TimeMarker& in_time_marker,
                                         const bool&                in_proxy_references_permitted) const
        {
            // Deferred state is consumed on the context thread before a draw captures it.
            if (m_defer_nonproxy && in_time_marker == OpenGL::LATEST_SNAPSHOT_AVAILABLE)
                return m_scratch_snapshot_ptr.get();
            auto        lock              = std::unique_lock<std::mutex>(m_mutex);
            const void* result_ptr        = nullptr;
            const auto  time_marker       = (in_time_marker == OpenGL::LATEST_SNAPSHOT_AVAILABLE) ? m_last_modified_time
                                                                                                  : in_time_marker;
            auto        snapshot_iterator = time_marker == m_last_modified_time
                ? std::prev(m_snapshots.end()) : m_snapshots.find(time_marker);

            vkgl_assert(snapshot_iterator != m_snapshots.end() );
            if (snapshot_iterator != m_snapshots.end() )
            {
                if (!in_proxy_references_permitted && !snapshot_iterator->second->internal_data_nonproxy_ptr)
                    snapshot_iterator->second->internal_data_nonproxy_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(
                        snapshot_iterator->second->internal_data_proxy_ptr.get(), true);
                result_ptr = (in_proxy_references_permitted && snapshot_iterator->second->internal_data_proxy_ptr)
                    ? snapshot_iterator->second->internal_data_proxy_ptr.get()
                    : snapshot_iterator->second->internal_data_nonproxy_ptr.get();
            }

            return result_ptr;
        }

        void* get_rw_tot_snapshot()
        {
            return m_scratch_snapshot_ptr.get();
        }

        void update_last_modified_time()
        {
            auto       lock                   = std::unique_lock<std::mutex>(m_mutex);
            const auto old_last_modified_time = m_last_modified_time;

            /* Update the "last modified time" timestamp */
            m_last_modified_time = std::max(std::chrono::high_resolution_clock::now(), old_last_modified_time + OpenGL::TimeMarker::duration(1));

            /* SLOW PATH: Insert a new ToT snapshot, set it to the scratch state we passed in the preceding
             *            get_internal_object_props_ptr() call time.
             * FAST PATH: Make the current scratch snapshot the new ToT snapshot. Copy its contents over
             *            to the former ToT snapshot and make it the new scratch snapshot. This saves us at least one mem alloc op.
             *
             * TODO: For immutable objects, we should always use a SUPER-FAST PATH which assumes only one snapshot will ever be needed,
             *       meaning we don't actually need the scratch/ToT distinction.
             *
             * NOTE: Fast path can only be exercised if about-to-become-obsolete ToT snapshot has zero non-ToT references
             *       (meaning there are outstanding backend ops which depend on the snapshot's existence).
             */
            {
                auto old_snapshot_iterator = m_snapshots.find(old_last_modified_time);

                if (old_snapshot_iterator->second->reference_count == 0 &&
                    old_snapshot_iterator->second->internal_data_proxy_ptr)
                {
                    /* FAST PATH */
                    {
                        /* Copy scratch state to the snapshot.. */
                        m_state_snapshot_accesors_ptr->copy_internal_data_object(m_scratch_snapshot_ptr.get                                (),
                                                                                 old_snapshot_iterator->second->internal_data_proxy_ptr.get() );

                        old_snapshot_iterator->second->internal_data_nonproxy_ptr.reset();
                        if (!m_defer_nonproxy)
                            old_snapshot_iterator->second->internal_data_nonproxy_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(old_snapshot_iterator->second->internal_data_proxy_ptr.get(),
                                                                                                                                              true /* in_convert_from_proxy_to_nonproxy */);

                        /* Move snapshot descriptor under the new timestamp */
                        m_snapshots[m_last_modified_time] = std::move(old_snapshot_iterator->second);
                    }

                    /* Drop the old snapshot map entry */
                    m_snapshots.erase(old_last_modified_time);
                }
                else
                {
                    /* SLOW PATH */
                    std::unique_ptr<StateSnapshot> new_snapshot_ptr;
                    void*                          old_scratch_snapshot_ptr = nullptr;

                    vkgl_assert(m_snapshots.find(m_last_modified_time) == m_snapshots.end() );

                    new_snapshot_ptr.reset(new StateSnapshot() );
                    vkgl_assert(new_snapshot_ptr != nullptr);

                    old_scratch_snapshot_ptr                  = m_scratch_snapshot_ptr.get();
                    new_snapshot_ptr->internal_data_proxy_ptr = std::move(m_scratch_snapshot_ptr);

                    if (!m_defer_nonproxy)
                        new_snapshot_ptr->internal_data_nonproxy_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(new_snapshot_ptr->internal_data_proxy_ptr.get(),
                                                                                                                             true /* in_convert_from_proxy_to_nonproxy */);

                    m_snapshots[m_last_modified_time] = std::move(new_snapshot_ptr);

                    /* Create a new scratch state. */
                    m_scratch_snapshot_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(old_scratch_snapshot_ptr,
                                                                                                       false /* in_convert_from_proxy_to_nonproxy */);
                    vkgl_assert(m_scratch_snapshot_ptr != nullptr);

                    /* Check if the previous ToT snapshot is being referenced. If not, it's safe to drop it.
                     * If there's at least 1 reference, the snapshot will be removed at some point in on_reference_destroyed()
                     */
                    if (m_snapshots.at(old_last_modified_time)->reference_count == 0)
                    {
                        m_snapshots.erase(old_last_modified_time);
                    }

                }
            }
        }

    private:
        /* Private type definitions */
        struct StateSnapshot
        {
            std::unique_ptr<void, std::function<void(void*)> > internal_data_nonproxy_ptr; /* all object references forbidden to have ALWAYS_LATEST timestamps                */
            std::unique_ptr<void, std::function<void(void*)> > internal_data_proxy_ptr;    /* any object reference embedded within is allowed to have ALWAYS_LATEST timestamp */
            std::weak_ptr<ObjectReferenceType> shared_reference;
            uint32_t reference_count = 0;
        };
        typedef std::unique_ptr<StateSnapshot> StateSnapshotUniquePtr;

        ObjectReferenceUniquePtrType acquire_reference(const PayloadType& payload, StateSnapshot* snapshot)
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            return acquire_reference_locked(payload, snapshot);
        }

        ObjectReferenceUniquePtrType acquire_reference_locked(const PayloadType& payload, StateSnapshot* snapshot)
        {
            if (payload.time_marker != OpenGL::LATEST_SNAPSHOT_AVAILABLE && snapshot == nullptr) {
                auto entry = payload.time_marker == m_last_modified_time
                    ? std::prev(m_snapshots.end()) : m_snapshots.find(payload.time_marker);
                vkgl_assert(entry != m_snapshots.end());
                if (entry == m_snapshots.end()) return nullptr;
                snapshot = entry->second.get();
            }
            if (snapshot != nullptr && !snapshot->internal_data_nonproxy_ptr)
                snapshot->internal_data_nonproxy_ptr = m_state_snapshot_accesors_ptr->clone_internal_data_object(
                    snapshot->internal_data_proxy_ptr.get(), true);
            ObjectReferenceUniquePtrType reference(new ObjectReferenceType(payload, this, snapshot, nullptr,
                [](void* owner, void* object, ObjectReferenceType* released) {
                    static_cast<SnapshotManager*>(owner)->release_reference(static_cast<StateSnapshot*>(object), released);
                },
                [](void* owner, void* object, const PayloadType& cloned) {
                    return static_cast<SnapshotManager*>(owner)->acquire_reference(cloned, static_cast<StateSnapshot*>(object));
                }));
            if (snapshot != nullptr) {
                ++snapshot->reference_count;
                ++m_snapshot_reference_count;
            } else {
                ++m_tot_snapshot_reference_count;
            }
            return reference;
        }

        void release_reference(StateSnapshot* snapshot, const ObjectReferenceType* in_reference_ptr)
        {
            const auto object_time_marker = in_reference_ptr->get_payload().time_marker;
            StateSnapshotUniquePtr retired_snapshot;
            bool notify_unreferenced = false;

            {
                auto lock = std::unique_lock<std::mutex>(m_mutex);

                /* Release the reference .. */
                {
                    if (in_reference_ptr->get_payload().time_marker != OpenGL::LATEST_SNAPSHOT_AVAILABLE)
                    {
                        if (snapshot == nullptr) {
                            const auto entry = m_snapshots.find(object_time_marker);
                            vkgl_assert(entry != m_snapshots.end());
                            if (entry == m_snapshots.end()) return;
                            snapshot = entry->second.get();
                        }
                        vkgl_assert(snapshot->reference_count > 0);
                        --snapshot->reference_count;
                        --m_snapshot_reference_count;
                        if (snapshot->reference_count == 0 && object_time_marker < m_last_modified_time) {
                            const auto entry = m_snapshots.find(object_time_marker);
                            retired_snapshot = std::move(entry->second);
                            m_snapshots.erase(entry);
                        }
                    }
                    else
                    {
                        vkgl_assert(m_tot_snapshot_reference_count > 0);
                        if (m_tot_snapshot_reference_count > 0) --m_tot_snapshot_reference_count;
                    }
                }
                notify_unreferenced = m_snapshot_reference_count == 0 && m_tot_snapshot_reference_count == 0;
            }

            retired_snapshot.reset();
            if (notify_unreferenced && m_on_all_references_deleted_func != nullptr && get_n_references(true) == 0)
            {
                m_on_all_references_deleted_func();
            }
        }

        /* Private variables */
        OpenGL::TimeMarker                                   m_last_modified_time;
        mutable std::mutex                                   m_mutex;
        const GLuint                                         m_object_id;
        std::unique_ptr<void, std::function<void(void*)> >   m_scratch_snapshot_ptr;
        std::map<OpenGL::TimeMarker, StateSnapshotUniquePtr> m_snapshots;
        uint32_t m_tot_snapshot_reference_count = 0;
        uint32_t m_snapshot_reference_count = 0;

        std::function<void()>    m_on_all_references_deleted_func;
        IStateSnapshotAccessors* m_state_snapshot_accesors_ptr;
        bool m_defer_nonproxy;
    };
};

#endif /* VKGL_SNAPSHOT_MANAGER_H */
