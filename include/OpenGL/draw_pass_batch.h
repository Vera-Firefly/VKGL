#ifndef VKGL_DRAW_PASS_BATCH_H
#define VKGL_DRAW_PASS_BATCH_H

#include <cstdint>
#include <vector>

namespace OpenGL { namespace DrawPassBatch {
    struct Attachment {
        const void* image;
        bool swapchain;
        uint32_t layout, depth_layout, aspects, location;
        uint32_t base_mip, mip_count, base_layer, layer_count;

        bool operator==(const Attachment& other) const {
            return image == other.image && swapchain == other.swapchain &&
                layout == other.layout && depth_layout == other.depth_layout &&
                aspects == other.aspects && location == other.location &&
                base_mip == other.base_mip && mip_count == other.mip_count &&
                base_layer == other.base_layer && layer_count == other.layer_count;
        }
    };

    struct Draw {
        bool eligible = false;
        std::vector<Attachment> attachments;
        std::vector<const void*> sampled_images;
    };

    inline bool valid(const Draw& draw) {
        if (!draw.eligible || draw.attachments.empty()) return false;
        for (const auto& attachment : draw.attachments)
            for (const auto image : draw.sampled_images)
                if (!attachment.swapchain && attachment.image == image) return false;
        return true;
    }

    inline bool compatible(const Draw& first, const Draw& next) {
        return valid(first) && valid(next) && first.attachments == next.attachments;
    }
} }

#endif
