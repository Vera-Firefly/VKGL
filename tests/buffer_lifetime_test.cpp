#include "OpenGL/frontend/gl_buffer_manager.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace VKGL { namespace Debug {
void assert_failed(const char* file, unsigned int line, const char* condition) {
    std::fprintf(stderr, "%s:%u: %s\n", file, line, condition);
    std::abort();
}
}}
namespace OpenGL {
const TimeMarker LATEST_SNAPSHOT_AVAILABLE{};
}

class LazyObjects : public OpenGL::GLObjectManager<OpenGL::GLVAOReference, OpenGL::GLVAOReferenceUniquePtr> {
public:
    LazyObjects() : GLObjectManager(1, false, true) { assert(init()); }
    unsigned created = 0;
protected:
    std::unique_ptr<void, std::function<void(void*)>> create_internal_data_object() override {
        ++created;
        return {new int(0), [](void* value) { delete static_cast<int*>(value); }};
    }
    std::unique_ptr<void, std::function<void(void*)>> clone_internal_data_object(const void* value, const bool&) override {
        return {new int(*static_cast<const int*>(value)), [](void* pointer) { delete static_cast<int*>(pointer); }};
    }
    void copy_internal_data_object(const void* source, void* destination) override {
        *static_cast<int*>(destination) = *static_cast<const int*>(source);
    }
};

int main() {
    {
        LazyObjects objects;
        std::vector<GLuint> names(4096);
        assert(objects.generate_ids(names.size(), names.data()));
        assert(objects.created == 0);
        assert(!objects.is_alive_id(names[0]));
        assert(objects.mark_id_as_alive(names[0]));
        assert(objects.created == 1);
        auto queued = objects.acquire_current_latest_snapshot_reference(names[0]);
        assert(objects.delete_ids(names.size(), names.data()));
        assert(objects.has_object(names[0]));
        assert(!objects.has_object(names[1]));
        queued.reset();
        assert(!objects.has_object(names[0]));
        assert(objects.created == 1);
        assert(objects.generate_ids(1, names.data()));
        auto reference = objects.acquire_current_latest_snapshot_reference(names[0]);
        assert(objects.created == 2);
        assert(objects.delete_ids(1, names.data()));
        reference.reset();
        assert(!objects.has_object(names[0]));
    }
    auto buffers = OpenGL::GLBufferManager::create();
    unsigned deleted = 0;
    for (unsigned iteration = 0; iteration < 1000; ++iteration) {
        GLuint id = 0;
        assert(buffers->generate_ids(1, &id));
        assert(buffers->mark_id_as_alive(id));
        assert(buffers->set_buffer_store_size(id, 64));
        const auto creation = buffers->get_object_creation_time(id);
        buffers->set_deletion_callback([&](GLuint actual, OpenGL::TimeMarker marker) {
            assert(actual == id && marker == creation);
            ++deleted;
        });
        auto bound = buffers->acquire_always_latest_snapshot_reference(id);
        auto queued = buffers->acquire_current_latest_snapshot_reference(id);
        assert(buffers->delete_ids(1, &id));
        assert(deleted == iteration);
        const OpenGL::BufferState* state = nullptr;
        const auto marker = queued->get_payload().time_marker;
        assert(buffers->get_buffer_state_ptr(id, &marker, &state));
        assert(state->size == 64);
        bound.reset();
        assert(deleted == iteration);
        std::thread scheduler([&] { queued.reset(); });
        scheduler.join();
        assert(deleted == iteration + 1);
        assert(!buffers->has_object(id));
    }
    buffers->set_deletion_callback({});
    GLuint id = 0;
    assert(buffers->generate_ids(1, &id));
    assert(buffers->mark_id_as_alive(id));
    assert(buffers->set_buffer_store_size(id, 64));
    auto vertex = buffers->acquire_shared_latest_snapshot_reference(id);
    auto index = buffers->acquire_shared_latest_snapshot_reference(id);
    assert(vertex == index);
    const auto old_marker = vertex->get_payload().time_marker;
    assert(buffers->set_buffer_store_size(id, 128));
    auto updated = buffers->acquire_shared_latest_snapshot_reference(id);
    assert(updated != vertex);
    assert(buffers->get_buffer_size(id, &old_marker) == 64);
    assert(buffers->get_buffer_size(id, &updated->get_payload().time_marker) == 128);
    assert(buffers->delete_ids(1, &id));
    vertex.reset();
    index.reset();
    assert(buffers->has_object(id));
    std::thread scheduler([&] { updated.reset(); });
    scheduler.join();
    assert(!buffers->has_object(id));
    GLuint reused = 0;
    assert(buffers->generate_ids(1, &reused) && reused == id);
    auto replacement = buffers->acquire_shared_latest_snapshot_reference(reused);
    assert(buffers->get_buffer_size(reused, &replacement->get_payload().time_marker) == 0);
    assert(buffers->delete_ids(1, &reused));
    replacement.reset();
}
