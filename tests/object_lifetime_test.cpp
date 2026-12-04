#include "Common/macros.h"
#include "OpenGL/frontend/gl_object_manager.h"
#include <cassert>
#include <cstdlib>
#include <thread>

namespace VKGL { namespace Debug {
void assert_failed(const char*, unsigned int, const char*) { std::abort(); }
}}
namespace OpenGL {
const TimeMarker LATEST_SNAPSHOT_AVAILABLE{};
}

class Objects final : public OpenGL::GLObjectManager<OpenGL::GLProgramReference, OpenGL::GLProgramReferenceUniquePtr> {
public:
    int deletions = 0;
    Objects() : GLObjectManager(1, false) { assert(init()); }
    int value(GLuint id, const OpenGL::TimeMarker& time) const {
        return *static_cast<const int*>(get_internal_object_props_ptr(id, &time));
    }
private:
    void on_object_deleted(const GLuint&) override { ++deletions; }
    std::unique_ptr<void, std::function<void(void*)>> create_internal_data_object() override {
        return {new int(0), [](void* p) { delete static_cast<int*>(p); }};
    }
    std::unique_ptr<void, std::function<void(void*)>> clone_internal_data_object(const void* p, const bool&) override {
        return {new int(*static_cast<const int*>(p)), [](void* v) { delete static_cast<int*>(v); }};
    }
    void copy_internal_data_object(const void* src, void* dst) override {
        *static_cast<int*>(dst) = *static_cast<const int*>(src);
    }
};

int main() {
    Objects objects;
    int backend_deletions = 0;
    objects.set_deletion_callback([&](GLuint object, OpenGL::TimeMarker creation) {
        assert(object != 0 && creation != OpenGL::TimeMarker{});
        ++backend_deletions;
    });
    GLuint id;
    assert(objects.generate_ids(1, &id));
    assert(objects.mark_id_as_alive(id));
    auto bound = objects.acquire_always_latest_snapshot_reference(id);
    auto queued = objects.acquire_current_latest_snapshot_reference(id);
    assert(objects.delete_ids(1, &id));
    assert(objects.deletions == 0);
    assert(backend_deletions == 0);
    auto captured = objects.acquire_current_latest_snapshot_reference(id);
    auto cloned = queued->clone();
    bound.reset(); queued.reset(); captured.reset();
    assert(objects.deletions == 0);
    cloned.reset();
    assert(objects.deletions == 1);
    assert(backend_deletions == 1);
    GLuint reused;
    assert(objects.generate_ids(1, &reused));
    assert(reused == id);
    assert(objects.delete_ids(1, &reused));
    assert(objects.deletions == 2);
    assert(backend_deletions == 2);
    GLuint stable;
    assert(objects.generate_ids(1, &stable));
    assert(objects.mark_id_as_alive(stable));
    auto retained = objects.acquire_current_latest_snapshot_reference(stable);
    std::thread reader([&] {
        for (int i = 0; i < 10000; ++i) {
            auto reference = retained->clone();
            assert(reference->get_payload().id == stable);
            assert(objects.get_object_creation_time(stable) == reference->get_payload().object_creation_time);
            assert(objects.value(stable, reference->get_payload().time_marker) == 0);
        }
    });
    for (int i = 0; i < 1000; ++i) {
        GLuint temporary;
        assert(objects.generate_ids(1, &temporary));
        assert(objects.mark_id_as_alive(temporary));
        assert(objects.delete_ids(1, &temporary));
    }
    reader.join();
    retained.reset();
    assert(objects.delete_ids(1, &stable));
}
