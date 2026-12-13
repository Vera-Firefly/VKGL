/* VKGL (c) 2018 Dominik Witczak
 *
 * This code is licensed under MIT license (see LICENSE.txt for details)
 */
#ifndef VKGL_REFERENCE_H
#define VKGL_REFERENCE_H

#include <chrono>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>


namespace OpenGL
{
    /* TODO: This is ugly since in a dire split of events a zero time marker may actually be reported for HP clock.
     *       The TimeMarker type should be extended to provide space for an additional flag telling "just use whatever's the latest"
     */
    typedef std::chrono::high_resolution_clock::time_point TimeMarker;

    extern const OpenGL::TimeMarker LATEST_SNAPSHOT_AVAILABLE;

    template<typename Reference>
    class ReferenceDeleter
    {
    public:
        ReferenceDeleter() = default;
        ReferenceDeleter(std::default_delete<Reference>) noexcept {}

        template<typename Callback, typename = typename std::enable_if<
            std::is_convertible<Callback, void (*)(Reference*)>::value>::type>
        ReferenceDeleter(Callback callback) noexcept : m_destroy(callback) {}

        void operator()(Reference* reference) const { m_destroy(reference); }

    private:
        static void destroy(Reference* reference) { delete reference; }
        void (*m_destroy)(Reference*) = destroy;
    };

    template<typename Payload>
    class ReferenceBase
    {
    public:
        /* Public functions */

        typedef std::unique_ptr<ReferenceBase<Payload>, ReferenceDeleter<ReferenceBase<Payload>>> ReferenceUniquePtr;

        using ReferenceCallback = void (*)(void*, void*, ReferenceBase*);
        using AcquireCallback = ReferenceUniquePtr (*)(void*, void*, const Payload&);

        ReferenceBase(const Payload&    in_payload,
                      void*             in_owner,
                      void*             in_object,
                      ReferenceCallback in_on_reference_created_func,
                      ReferenceCallback in_on_reference_destroyed_func,
                      AcquireCallback   in_acquire_reference_func)
            :m_owner                     (in_owner),
             m_object                    (in_object),
             m_acquire_reference_func     (in_acquire_reference_func),
             m_on_reference_destroyed_func(in_on_reference_destroyed_func),
             m_payload                    (in_payload)
        {
            if (in_on_reference_created_func != nullptr)
                in_on_reference_created_func(m_owner, m_object, this);
        }

        ~ReferenceBase()
        {
            if (m_on_reference_destroyed_func != nullptr)
            {
                m_on_reference_destroyed_func(m_owner, m_object, this);
            }
        }

        ReferenceUniquePtr clone() const
        {
            /* When cloning, make sure to create a reference that points to exactly the same snapshot
             * of the same object this reference is pointing at!
             */
            return m_acquire_reference_func(m_owner, m_object, m_payload);
        }

        const Payload& get_payload() const
        {
            return m_payload;
        }

        bool operator==(const ReferenceBase<Payload>& in_ref) const
        {
            return (m_payload == in_ref.m_payload);
        }

        bool operator!=(const ReferenceBase<Payload>& in_ref) const
        {
            return (m_payload != in_ref.m_payload);
        }
    private:

        ReferenceBase<Payload>           (const ReferenceBase<Payload>&);
        ReferenceBase<Payload>& operator=(const ReferenceBase<Payload>&);

        /* Private variables */
        void* m_owner;
        void* m_object;
        AcquireCallback m_acquire_reference_func;
        ReferenceCallback m_on_reference_destroyed_func;

        const Payload m_payload;
    };
}

#endif /* VKGL_REFERENCE_H */
