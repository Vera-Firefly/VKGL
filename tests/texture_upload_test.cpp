#include "OpenGL/texture_upload.h"
#include <cassert>
#include <cstdio>

using namespace OpenGL;
int main() {
    size_t staging;
    for (size_t used : {size_t(0), size_t(262144), size_t(287628), size_t(524291)}) {
        assert(TextureUpload::staging_offset(used, staging));
        assert(staging >= used && staging - used < 48);
        for (size_t texel : {1, 2, 3, 4, 6, 8, 12, 16}) assert(staging % texel == 0);
    }
    assert(!TextureUpload::staging_offset(SIZE_MAX, staging));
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
    size_t image_stride;
    unpack = {4, 3, 1, 1, false};
    assert(TextureUpload::volume_layout(2, 2, 2, 1, unpack, 4, 1, stride, image_stride, offset, size));
    assert(stride == 4 && image_stride == 16 && offset == 21 && size == 43);
    std::vector<uint8_t> volume(43);
    volume[21] = 1; volume[22] = 2; volume[25] = 3; volume[26] = 4;
    volume[37] = 5; volume[38] = 6; volume[41] = 7; volume[42] = 8;
    assert(TextureUpload::copy_volume(volume.data(), 2, 2, 2, 1, 1, 1, 255, unpack, 4, 1, output));
    assert((output == std::vector<uint8_t>{1,2,3,4,5,6,7,8}));
    const uint16_t half_rgb[] = {0x3c00, 0x3800, 0x3400, 0x3000, 0x2c00, 0x2800};
    unpack = {2, 0, 0, 0, false};
    assert(TextureUpload::copy_volume(half_rgb, 1, 1, 2, 3, 4, 2, 0x3c00, unpack, 0, 0, output));
    const uint16_t half_rgba[] = {0x3c00, 0x3800, 0x3400, 0x3c00, 0x3000, 0x2c00, 0x2800, 0x3c00};
    assert(output.size() == sizeof(half_rgba) && memcmp(output.data(), half_rgba, sizeof(half_rgba)) == 0);
    unpack.swap_bytes = true;
    assert(TextureUpload::copy_volume(half_rgb, 1, 1, 2, 3, 4, 2, 0x3c00, unpack, 0, 0, output));
    assert(output[0] == 0x3c && output[1] == 0 && output[6] == 0 && output[7] == 0x3c);
    unpack = {4, 0, 0, 0, false};
    assert(!TextureUpload::volume_layout(1, 1, SIZE_MAX, 4, unpack, 0, 0, stride, image_stride, offset, size));
    assert(!TextureUpload::volume_layout(1, 1, 2, 4, unpack, SIZE_MAX, 0, stride, image_stride, offset, size));
    assert(!TextureUpload::volume_layout(1, 1, 2, 4, unpack, 0, SIZE_MAX, stride, image_stride, offset, size));
    puts("Texture upload conversion: PASS (rows, volumes, half floats, padding, skips, swap bytes, overflow)");
}
