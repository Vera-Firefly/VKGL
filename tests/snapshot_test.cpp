#include "Common/macros.h"
#include "OpenGL/frontend/snapshot_manager.h"
#include <cassert>
#include <cstdlib>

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
    std::unique_ptr<void, std::function<void(void*)>> create_internal_data_object() override {
        return {new int(0), [](void* p) { delete static_cast<int*>(p); }};
    }
    std::unique_ptr<void, std::function<void(void*)>> clone_internal_data_object(const void* p, const bool& resolve) override {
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
}
