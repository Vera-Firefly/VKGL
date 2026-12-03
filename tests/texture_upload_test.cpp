#include "OpenGL/texture_upload.h"
#include <cassert>
#include <cstdio>

using namespace OpenGL;
int main() {
    std::vector<uint8_t> output;
    TextureUpload::Unpack unpack = {4, 0, 0, 0, false};
    const uint8_t rgb[] = {1,2,3, 4,5,6, 7,8,9, 90,90,90, 10,11,12, 13,14,15, 16,17,18};
    assert(TextureUpload::convert(rgb, 3, 2, PixelFormat::RGB, PixelType::Unsigned_Byte, unpack, 4, false, output));
    assert((output == std::vector<uint8_t>{1,2,3,255, 4,5,6,255, 7,8,9,255, 10,11,12,255, 13,14,15,255, 16,17,18,255}));
    unpack = {4, 3, 1, 1, false};
    assert(TextureUpload::convert(rgb, 2, 1, PixelFormat::BGR, PixelType::Unsigned_Byte, unpack, 4, true, output));
    assert((output == std::vector<uint8_t>{13,14,15,255,16,17,18,255}));
    const uint32_t packed = 0xff332211;
    unpack = {1, 0, 0, 0, false};
    assert(TextureUpload::convert(&packed, 1, 1, PixelFormat::BGRA, PixelType::Unsigned_Int_8_8_8_8_Rev, unpack, 4, false, output));
    assert((output == std::vector<uint8_t>{0x33,0x22,0x11,0xff}));
    assert(TextureUpload::convert(&packed, 1, 1, PixelFormat::RGBA, PixelType::Unsigned_Int_8_8_8_8, unpack, 4, false, output));
    assert((output == std::vector<uint8_t>{0xff,0x33,0x22,0x11}));
    unpack.swap_bytes = true;
    assert(TextureUpload::convert(&packed, 1, 1, PixelFormat::RGBA, PixelType::Unsigned_Int_8_8_8_8_Rev, unpack, 4, false, output));
    assert((output == std::vector<uint8_t>{0xff,0x33,0x22,0x11}));
    assert(!TextureUpload::convert(&packed, 1, 1, PixelFormat::RGBA, PixelType::Float, unpack, 4, false, output));
    size_t stride, offset, size;
    unpack = {4, 0, 0, 0, false};
    assert(TextureUpload::source_layout(3, 2, 3, unpack, stride, offset, size));
    assert(stride == 12 && offset == 0 && size == 21);
    unpack = {4, 3, 1, 1, false};
    assert(TextureUpload::source_layout(2, 1, 3, unpack, stride, offset, size));
    assert(stride == 12 && offset == 15 && size == 21);
    unpack.skip_rows = SIZE_MAX;
    assert(!TextureUpload::source_layout(3, 2, 3, unpack, stride, offset, size));
    unpack = {4, SIZE_MAX, 0, 0, false};
    assert(!TextureUpload::source_layout(1, 1, 4, unpack, stride, offset, size));
    unpack = {3, 0, 0, 0, false};
    assert(!TextureUpload::convert(&packed, 1, 1, PixelFormat::RGBA, PixelType::Unsigned_Byte, unpack, 4, false, output));
    puts("Texture upload conversion: PASS (padding, skips, BGRA, packed types, swap bytes, overflow)");
}
