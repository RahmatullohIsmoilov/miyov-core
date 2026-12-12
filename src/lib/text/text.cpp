// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// vexel-text: Phase 0 text context and font registry. Shaping (HarfBuzz),
// rasterization (FreeType atlas) and IME bridging land in Phase 2; those entry
// points validate arguments and return VX_ERROR_NOT_IMPLEMENTED.

#include "vexel/text.h"

#include <cstdint>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <vector>

struct vx_font {};
struct vx_text_layout {};

struct vx_text_context {
    uint32_t antialias = VX_TEXT_AA_GRAYSCALE;
    std::map<std::string, std::vector<uint8_t>> memory_fonts;
    std::map<std::string, std::string> file_fonts;
};

extern "C" {

vx_result vx_text_context_create(vx_text_context **out_context) {
    if (out_context == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    std::unique_ptr<vx_text_context> ctx(new (std::nothrow) vx_text_context());
    if (!ctx) {
        *out_context = nullptr;
        return VX_ERROR_OUT_OF_MEMORY;
    }
    *out_context = ctx.release(); // ownership passes to the caller
    return VX_OK;
}

void vx_text_context_destroy(vx_text_context *context) {
    std::unique_ptr<vx_text_context> owner(context);
}

vx_result vx_text_set_antialias(vx_text_context *context, uint32_t mode) {
    if (context == nullptr || mode > VX_TEXT_AA_NONE) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    context->antialias = mode;
    return VX_OK;
}

vx_result vx_font_register_memory(vx_text_context *context, const char *family, const void *data,
                                  size_t size) {
    if (context == nullptr || family == nullptr || family[0] == '\0' || data == nullptr ||
        size == 0) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        const auto *bytes = static_cast<const uint8_t *>(data);
        auto [it, inserted] = context->memory_fonts.try_emplace(family);
        if (!inserted) {
            return VX_ERROR_ALREADY_EXISTS;
        }
        it->second.assign(bytes, bytes + size);
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_font_register_file(vx_text_context *context, const char *family,
                                const char *path_utf8) {
    if (context == nullptr || family == nullptr || family[0] == '\0' || path_utf8 == nullptr ||
        path_utf8[0] == '\0') {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    try {
        if (!context->file_fonts.try_emplace(family, path_utf8).second) {
            return VX_ERROR_ALREADY_EXISTS;
        }
    } catch (const std::bad_alloc &) {
        return VX_ERROR_OUT_OF_MEMORY;
    }
    return VX_OK;
}

vx_result vx_font_create(vx_text_context *context, const vx_font_desc *desc, vx_font **out_font) {
    if (out_font != nullptr) {
        *out_font = nullptr;
    }
    if (context == nullptr || desc == nullptr || desc->struct_size < sizeof(vx_font_desc) ||
        out_font == nullptr || desc->size <= 0.0f) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (FreeType faces)
}

void vx_font_destroy(vx_font *font) { std::unique_ptr<vx_font> owner(font); }

vx_result vx_text_layout_create(vx_text_context *context, const vx_text_layout_desc *desc,
                                vx_text_layout **out_layout) {
    if (out_layout != nullptr) {
        *out_layout = nullptr;
    }
    if (context == nullptr || desc == nullptr || desc->struct_size < sizeof(vx_text_layout_desc) ||
        out_layout == nullptr || (desc->utf8 == nullptr && desc->utf8_length != 0) ||
        desc->font == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (HarfBuzz shaping)
}

void vx_text_layout_destroy(vx_text_layout *layout) {
    std::unique_ptr<vx_text_layout> owner(layout);
}

vx_result vx_text_layout_get_metrics(const vx_text_layout *layout, vx_text_metrics *out_metrics) {
    if (layout == nullptr || out_metrics == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (HarfBuzz)
}

vx_result vx_text_layout_hit_test(const vx_text_layout *layout, vx_point point,
                                  size_t *out_byte_offset) {
    (void)point;
    if (layout == nullptr || out_byte_offset == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (HarfBuzz)
}

vx_result vx_text_layout_caret_rect(const vx_text_layout *layout, size_t byte_offset,
                                    vx_rect *out_rect) {
    (void)byte_offset;
    if (layout == nullptr || out_rect == nullptr) {
        return VX_ERROR_INVALID_ARGUMENT;
    }
    return VX_ERROR_NOT_IMPLEMENTED; // PHASE 0 PLACEHOLDER: real implementation in Phase 2 (HarfBuzz)
}

} // extern "C"
