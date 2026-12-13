#include "Common/macros.h"
#include "OpenGL/frontend/snapshot_manager.h"
#include <cassert>
#include <cstdlib>
#include <condition_variable>
#include <thread>

namespace VKGL { namespace Debug {
void assert_failed(const char*, unsigned int, const char*) { std::abort(); }
}}

namespace OpenGL {
const TimeMarker LATEST_SNAPSHOT_AVAILABLE{};
}
struct Payload { OpenGL::TimeMarker time_marker; };
using Reference = OpenGL::ReferenceBase<Payload>;
class State : public OpenGL::IStateSnapshotAccessors {
public:
    int conversions = 0;
    std::function<void()> before_clone;
    std::unique_ptr<void, std::function<void(void*)>> create_internal_data_object() override {
        return {new int(0), [](void* p) { delete static_cast<int*>(p); }};
    }
    std::unique_ptr<void, std::function<void(void*)>> clone_internal_data_object(const void* p, const bool& resolve) override {
        if (before_clone) before_clone();
        conversions += resolve;
        return {new int(*static_cast<const int*>(p)), [](void* value) { delete static_cast<int*>(value); }};
    }
    void copy_internal_data_object(const void* src, void* dst) override {
        *static_cast<int*>(dst) = *static_cast<const int*>(src);
    }
};
int main() {
    State state;
    OpenGL::SnapshotManager<Reference, Reference::ReferenceUniquePtr, Payload> snapshots(
        0, &state, OpenGL::TimeMarker::clock::now(), nullptr, true);
    for (int i = 0; i < 1000; ++i) *static_cast<int*>(snapshots.get_rw_tot_snapshot()) = i;
    assert(state.conversions == 0);
    snapshots.update_last_modified_time();
    const auto first_time = snapshots.get_last_modified_time();
    auto first = snapshots.acquire_reference({first_time});
    assert(state.conversions == 1);
    auto clone = first->clone();
    assert(state.conversions == 1);
    assert(snapshots.get_n_references(false) == 2);
    auto latest = snapshots.acquire_reference({OpenGL::LATEST_SNAPSHOT_AVAILABLE});
    assert(snapshots.get_n_references(false) == 2);
    assert(snapshots.get_n_references(true) == 3);
    *static_cast<int*>(snapshots.get_rw_tot_snapshot()) = 1234;
    snapshots.update_last_modified_time();
    auto second = snapshots.acquire_reference({snapshots.get_last_modified_time()});
    assert(state.conversions == 2);
    assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(first_time, false)) == 999);
    assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(second->get_payload().time_marker, false)) == 1234);
    first.reset(); clone.reset();
    assert(snapshots.get_n_snapshots() == 1);
    *static_cast<int*>(snapshots.get_rw_tot_snapshot()) = 2000;
    auto captured = snapshots.capture_resolved_reference();
    const auto captured_time = captured->get_payload().time_marker;
    auto captured_clone = captured->clone();
    const auto conversions = state.conversions;
    *static_cast<int*>(snapshots.get_rw_tot_snapshot()) = 2001;
    auto newer = snapshots.capture_resolved_reference();
    assert(state.conversions == conversions + 1);
    assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(captured_time, false)) == 2000);
    assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(captured_time, true)) == 2000);
    assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(newer->get_payload().time_marker, false)) == 2001);
    captured.reset(); captured_clone.reset(); newer.reset();
    snapshots.update_last_modified_time();
    assert(snapshots.get_n_references(false) == 1);
    assert(snapshots.get_n_references(true) == 2);
    latest.reset();
    assert(snapshots.get_n_references(true) == 1);
    for (int i = 0; i < 1000; ++i) {
        *static_cast<int*>(snapshots.get_rw_tot_snapshot()) = i;
        snapshots.update_last_modified_time();
    }
    assert(snapshots.get_last_modified_time() > first_time);
    assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(second->get_payload().time_marker, false)) == 1234);
    std::vector<Reference::ReferenceUniquePtr> references;
    for (int i = 0; i < 1024; ++i) {
        snapshots.update_last_modified_time();
        references.push_back(snapshots.acquire_reference({snapshots.get_last_modified_time()}));
    }
    assert(snapshots.get_n_references(false) == references.size() + 1);
    references.erase(references.begin(), references.begin() + 512);
    assert(snapshots.get_n_references(false) == references.size() + 1);
    references.clear();
    second.reset();
    assert(snapshots.get_n_references(true) == 0);
    assert(snapshots.get_n_snapshots() == 1);
    auto retained = snapshots.capture_resolved_reference();
    std::mutex mutex;
    std::condition_variable changed;
    bool cloning = false, resume = false, released = false;
    state.before_clone = [&] {
        std::unique_lock<std::mutex> lock(mutex);
        cloning = true;
        changed.notify_all();
        changed.wait(lock, [&] { return resume; });
    };
    Reference::ReferenceUniquePtr concurrent;
    std::thread capture([&] { concurrent = snapshots.capture_resolved_reference(); });
    {
        std::unique_lock<std::mutex> lock(mutex);
        assert(changed.wait_for(lock, std::chrono::seconds(5), [&] { return cloning; }));
    }
    std::thread retire([&] {
        retained.reset();
        std::lock_guard<std::mutex> lock(mutex);
        released = true;
        changed.notify_all();
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        assert(changed.wait_for(lock, std::chrono::seconds(5), [&] { return released; }));
        resume = true;
        changed.notify_all();
    }
    capture.join();
    retire.join();
    state.before_clone = {};
    concurrent.reset();
    auto latest_shared = snapshots.acquire_shared_reference({snapshots.get_last_modified_time()});
    std::thread shared_reader([&] {
        for (int i = 0; i < 10000; ++i) {
            auto shared = snapshots.acquire_shared_reference(latest_shared->get_payload());
            assert(shared == latest_shared);
            auto cloned = shared->clone();
            assert(cloned->get_payload().time_marker == latest_shared->get_payload().time_marker);
        }
    });
    for (int i = 0; i < 10000; ++i) {
        auto shared = snapshots.acquire_shared_reference(latest_shared->get_payload());
        assert(shared == latest_shared);
    }
    shared_reader.join();
    assert(snapshots.get_n_references(false) == 1);
    latest_shared.reset();
    assert(snapshots.get_n_references(false) == 0);
    const Payload shared_payload{snapshots.get_last_modified_time()};
    std::thread renew([&] {
        for (int i = 0; i < 10000; ++i) {
            auto shared = snapshots.acquire_shared_reference(shared_payload);
            assert(shared->get_payload().time_marker == shared_payload.time_marker);
        }
    });
    for (int i = 0; i < 10000; ++i) {
        auto shared = snapshots.acquire_shared_reference(shared_payload);
        assert(shared->get_payload().time_marker == shared_payload.time_marker);
    }
    renew.join();
    assert(snapshots.get_n_references(false) == 0);
    auto pinned = snapshots.capture_resolved_reference();
    const auto pinned_time = pinned->get_payload().time_marker;
    const auto pinned_value = *static_cast<const int*>(snapshots.get_readonly_snapshot(pinned_time, false));
    std::thread clone_old([&] {
        for (int i = 0; i < 10000; ++i) {
            auto first_clone = pinned->clone();
            auto second_clone = first_clone->clone();
            assert(second_clone->get_payload().time_marker == pinned_time);
            assert(*static_cast<const int*>(snapshots.get_readonly_snapshot(pinned_time, false)) == pinned_value);
        }
    });
    for (int i = 0; i < 1000; ++i) {
        *static_cast<int*>(snapshots.get_rw_tot_snapshot()) = i;
        auto current = snapshots.capture_resolved_reference();
    }
    clone_old.join();
    assert(snapshots.get_n_references(false) == 1);
    pinned.reset();
    assert(snapshots.get_n_references(true) == 0);
    assert(snapshots.get_n_snapshots() == 1);
}
