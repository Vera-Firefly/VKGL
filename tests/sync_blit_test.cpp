#include "OpenGL/info_log.h"
#include "OpenGL/sync_object.h"
#include "OpenGL/blit_geometry.h"
#include "OpenGL/pixel_readback.h"
#include <cassert>
#include <atomic>
#include <memory>
#include <thread>

int main() {
    {
        using namespace OpenGL;
        TextureUpload::Unpack pack = {4, 0, 0, 0, false};
        std::vector<uint8_t> converted;
        std::vector<uint8_t> depth = {0, 0, 255, 255};
        assert(PixelReadback::convert(depth, 2, 1, PixelReadback::Storage::Depth16, false,
            PixelFormat::Depth_Component, PixelType::Float, pack, converted));
        float values[2]; memcpy(values, converted.data(), sizeof(values));
        assert(values[0] == 0 && values[1] == 1);
        depth = {255, 255, 255, 0};
        assert(PixelReadback::convert(depth, 1, 1, PixelReadback::Storage::Depth24, false,
            PixelFormat::Depth_Component, PixelType::Unsigned_Int, pack, converted));
        uint32_t value; memcpy(&value, converted.data(), 4); assert(value == UINT32_MAX);
        std::vector<uint8_t> colors = {10, 20, 30, 40, 50, 60, 70, 80};
        pack = {8, 3, 1, 1, false};
        assert(PixelReadback::convert(colors, 1, 2, PixelReadback::Storage::BGRA8, true,
            PixelFormat::RGB, PixelType::Unsigned_Byte, pack, converted));
        assert(converted.size() == 38 && converted[19] == 70 && converted[20] == 60 && converted[21] == 50);
        assert(converted[35] == 30 && converted[36] == 20 && converted[37] == 10);
        assert(!PixelReadback::convert({}, 1, 1, PixelReadback::Storage::Depth32F, false,
            PixelFormat::Depth_Component, PixelType::Float, pack, converted));
        assert(!PixelReadback::convert(colors, 1, 1, PixelReadback::Storage::BGRA8, false,
            PixelFormat::Depth_Component, PixelType::Float, pack, converted));
        pack = {4, 0, 0, 0, true};
        assert(PixelReadback::convert({0, 128}, 1, 1, PixelReadback::Storage::Depth16, false,
            PixelFormat::Depth_Component, PixelType::Unsigned_Short, pack, converted));
        assert(converted[0] == 128 && converted[1] == 0);
    }
    {
        char log[5] = {'x', 'x', 'x', 'x', 'x'};
        assert(OpenGL::InfoLog::copy("abcdef", 4, log) == 3);
        assert(std::strcmp(log, "abc") == 0 && log[4] == 'x');
        assert(OpenGL::InfoLog::copy("", 4, log) == 0 && log[0] == '\0');
        assert(OpenGL::InfoLog::copy("abcd", 1, log) == 0 && log[0] == '\0');
        log[0] = 'x';
        assert(OpenGL::InfoLog::copy("abcd", 0, log) == 0 && log[0] == 'x');
    }

    using Sync = OpenGL::SyncObject;
    Sync sync;
    assert(sync.poll() == Sync::Result::Timeout);
    assert(sync.wait(0) == Sync::Result::Timeout);
    std::atomic<bool> signaled{false};
    std::thread publisher([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        sync.publish([&] { return signaled ? Sync::Result::Signaled : Sync::Result::Timeout; },
                     [&](uint64_t remaining) {
                         assert(remaining < 1000000000);
                         signaled = true;
                         return Sync::Result::Signaled;
                     });
    });
    assert(sync.wait(1000000000) == Sync::Result::Signaled);
    publisher.join();
    assert(sync.poll() == Sync::Result::Signaled);
    Sync failed;
    failed.fail();
    assert(failed.poll() == Sync::Result::Failed);
    assert(failed.wait(0) == Sync::Result::Failed);
    {
        auto resource = std::make_shared<int>(1);
        std::weak_ptr<int> retained = resource;
        auto pending = std::make_shared<Sync>();
        auto queued = pending;
        pending.reset();
        queued->publish([resource] { return Sync::Result::Signaled; },
                        [resource](uint64_t) { return Sync::Result::Signaled; });
        resource.reset();
        assert(!retained.expired());
        queued.reset();
        assert(retained.expired());
    }
    using OpenGL::BlitGeometry::clip_axis;
    double s0 = 0, s1 = 100, d0 = 0, d1 = 200;
    assert(clip_axis(s0, s1, d0, d1, 100, 200, true, 50, 100));
    assert(s0 == 25 && s1 == 75 && d0 == 50 && d1 == 150);
    s0 = 100; s1 = 0; d0 = 0; d1 = 200;
    assert(clip_axis(s0, s1, d0, d1, 100, 200, true, 50, 100));
    assert(s0 == 75 && s1 == 25 && d0 == 50 && d1 == 150);
    s0 = -50; s1 = 50; d0 = 0; d1 = 100;
    assert(clip_axis(s0, s1, d0, d1, 100, 100, false, 0, 0));
    assert(s0 == 0 && s1 == 50 && d0 == 50 && d1 == 100);
    s0 = 0; s1 = 100; d0 = 200; d1 = 0;
    assert(clip_axis(s0, s1, d0, d1, 100, 200, true, 50, 100));
    assert(s0 == 25 && s1 == 75 && d0 == 150 && d1 == 50);
    s0 = 0; s1 = 100; d0 = 0; d1 = 100;
    assert(!clip_axis(s0, s1, d0, d1, 100, 100, true, 150, 10));
}
