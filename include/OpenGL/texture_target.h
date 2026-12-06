#ifndef VKGL_TEXTURE_TARGET_H
#define VKGL_TEXTURE_TARGET_H

#include "OpenGL/types_enums.h"

namespace OpenGL {
inline int cube_face_layer(TextureTarget target) {
    switch (target) {
        case TextureTarget::Cube_Map_Positive_X: return 0;
        case TextureTarget::Cube_Map_Negative_X: return 1;
        case TextureTarget::Cube_Map_Positive_Y: return 2;
        case TextureTarget::Cube_Map_Negative_Y: return 3;
        case TextureTarget::Cube_Map_Positive_Z: return 4;
        case TextureTarget::Cube_Map_Negative_Z: return 5;
        default: return -1;
    }
}
inline TextureTarget texture_binding_target(TextureTarget target) {
    return cube_face_layer(target) >= 0 ? TextureTarget::Cube_Map : target;
}
}
#endif
