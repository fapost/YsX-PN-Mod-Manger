#pragma once

#include <cmath>
#include <cstdint>

namespace ysx_icon_uv {

// Vanilla pixel areas for the 7 inline icon atlases in TableB (0x140AF2230):
//   [0] ui_item_icon   2048x4096 (cell 128x128)
//   [1] ui_key         2048x512 JP / 1024x1024 CN (same area 1,048,576; cell 64x64)
//   [2] ui_marker_icon 1024x1024 (cell 192x192)
//   [3] ui_skill_icon  1024x2048 (cell 128x128)
//   [4] ui_ship_custom 512x512   (cell 128x128)
//   [5] ui_help_icon   512x256   (cell 64x64)
//   [6] ui_mapicon     512x512   (cell 64x64)
inline constexpr uint64_t kVanillaAtlasArea[7] = {
    2048ULL * 4096ULL,
    2048ULL * 512ULL,
    1024ULL * 1024ULL,
    1024ULL * 2048ULL,
    512ULL  * 512ULL,
    512ULL  * 256ULL,
    512ULL  * 512ULL,
};

// Rescales the pixel UV rect returned by GetIconUvRect when an HD replacement atlas
// is loaded at >1x resolution (e.g. 2x or 4x). Leaves 1x vanilla atlases untouched.
inline bool RescaleIconUvRect(uint32_t atlas_id, uint32_t tex_w, uint32_t tex_h, float rect[4]) {
    if (!rect || atlas_id >= 7u || tex_w == 0u || tex_h == 0u) return false;
    const float cell_w = rect[2];
    const float cell_h = rect[3];
    if (!(cell_w > 0.0f) || !(cell_h > 0.0f) || !std::isfinite(cell_w) || !std::isfinite(cell_h)) {
        return false;
    }

    const double area = static_cast<double>(tex_w) * static_cast<double>(tex_h);
    const double ratio = std::sqrt(area / static_cast<double>(kVanillaAtlasArea[atlas_id]));
    if (!std::isfinite(ratio) || ratio <= 1.25 || ratio > 16.0) return false;

    const float scale = static_cast<float>(std::floor(ratio + 0.5));
    const float orig_cols_f = static_cast<float>(tex_w) / cell_w;
    if (!std::isfinite(orig_cols_f) || orig_cols_f < 1.0f) return false;
    const uint32_t orig_cols = static_cast<uint32_t>(orig_cols_f);

    const float scaled_w = cell_w * scale;
    const float scaled_h = cell_h * scale;
    const float new_cols_f = static_cast<float>(tex_w) / scaled_w;
    if (!std::isfinite(new_cols_f) || new_cols_f < 1.0f) return false;
    const uint32_t new_cols = static_cast<uint32_t>(new_cols_f);

    const long col_i = std::lround(static_cast<double>(rect[0]) / static_cast<double>(cell_w));
    const long row_i = std::lround(static_cast<double>(rect[1]) / static_cast<double>(cell_h));
    if (col_i < 0 || row_i < 0) return false;

    const uint32_t final_idx = static_cast<uint32_t>(row_i) * orig_cols + static_cast<uint32_t>(col_i);
    rect[0] = static_cast<float>(final_idx % new_cols) * scaled_w;
    rect[1] = static_cast<float>(final_idx / new_cols) * scaled_h;
    rect[2] = scaled_w;
    rect[3] = scaled_h;
    return true;
}

} // namespace ysx_icon_uv
