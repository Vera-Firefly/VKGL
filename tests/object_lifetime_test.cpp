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
    void set_value(GLuint id, int value) {
        *static_cast<int*>(get_internal_object_props_ptr(id, nullptr)) = value;
        assert(update_last_modified_time(id));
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
    {
        OpenGL::Namespace names(1);
        std::vector<GLuint> ids(65536), reused(ids.size());
        names.allocate(static_cast<uint32_t>(ids.size()), ids.data());
        for (size_t i = 0; i < ids.size(); ++i) assert(ids[i] == i + 1);
        std::reverse(ids.begin(), ids.end());
        names.release(static_cast<uint32_t>(ids.size()), ids.data());
        names.allocate(static_cast<uint32_t>(reused.size()), reused.data());
        for (size_t i = 0; i < ids.size(); ++i) assert(reused[i] == ids[ids.size() - 1 - i]);
        names.release(static_cast<uint32_t>(reused.size()), reused.data());
        names.allocate(static_cast<uint32_t>(ids.size()), ids.data());
        std::sort(ids.begin(), ids.end());
        for (size_t i = 0; i < ids.size(); ++i) assert(ids[i] == i + 1);
        GLuint fresh;
        names.allocate(1, &fresh);
        assert(fresh == ids.size() + 1);
    }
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
    objects.set_value(stable, 7);
    auto shared = objects.acquire_shared_latest_snapshot_reference(stable);
    auto same = objects.acquire_shared_latest_snapshot_reference(stable);
    assert(shared == same);
    objects.set_value(stable, 8);
    auto changed = objects.acquire_shared_latest_snapshot_reference(stable);
    assert(changed != shared);
    assert(objects.value(stable, shared->get_payload().time_marker) == 7);
    assert(objects.value(stable, changed->get_payload().time_marker) == 8);
    auto updated = objects.acquire_current_latest_snapshot_reference(stable);
    assert(updated->get_payload().time_marker != retained->get_payload().time_marker);
    assert(objects.value(stable, updated->get_payload().time_marker) == 8);
    assert(objects.value(stable, retained->get_payload().time_marker) == 0);
    updated.reset();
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
    shared.reset(); same.reset();
    assert(objects.delete_ids(1, &stable));
    assert(objects.value(stable, changed->get_payload().time_marker) == 8);
    changed.reset();
    GLuint recycled;
    assert(objects.generate_ids(1, &recycled));
    assert(recycled == stable);
    auto replacement = objects.acquire_shared_latest_snapshot_reference(recycled);
    assert(objects.value(recycled, replacement->get_payload().time_marker) == 0);
    assert(objects.delete_ids(1, &recycled));
    replacement.reset();
}
