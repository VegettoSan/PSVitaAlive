#ifndef PSVITAALIVE_UI_PGF_SMOOTHING_H
#define PSVITAALIVE_UI_PGF_SMOOTHING_H

/*
 * Smooth downscaled PGF text.
 *
 * vita2d rasterizes PGF glyphs once at the font's native size into a glyph
 * atlas and scales them at draw time. The atlas is created with a POINT
 * minification filter, so every call site that draws text with scale < 1
 * (almost the whole UI: 0.5–0.9) drops whole pixel rows/columns and the text
 * looks jagged and pixelated. Switching the atlas to LINEAR min/mag filtering
 * gives properly anti-aliased text.
 *
 * vita2d_pgf is opaque in <vita2d.h>; these mirror the private layouts in the
 * VitaSDK vita2d (vita2d_pgf.c / texture_atlas.c), verified against the
 * linked libvita2d.a: vita2d_pgf { lib_handle; font_handle_list; atlas; ... }
 * and texture_atlas { texture; bp_root; htab; }.
 */

#include <vita2d.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct psva_vita2d_texture_atlas_layout {
    vita2d_texture* texture;
    void* bp_root;
    void* htab;
} psva_vita2d_texture_atlas_layout;

typedef struct psva_vita2d_pgf_layout {
    void* lib_handle;
    void* font_handle_list;
    psva_vita2d_texture_atlas_layout* atlas;
} psva_vita2d_pgf_layout;

static inline void psva_smooth_pgf_text(vita2d_pgf* font) {
    if (!font) return;
    psva_vita2d_texture_atlas_layout* atlas = ((psva_vita2d_pgf_layout*)font)->atlas;
    if (!atlas || !atlas->texture) return;
    vita2d_texture_set_filters(atlas->texture,
                               SCE_GXM_TEXTURE_FILTER_LINEAR,
                               SCE_GXM_TEXTURE_FILTER_LINEAR);
}

#ifdef __cplusplus
}
#endif

#endif /* PSVITAALIVE_UI_PGF_SMOOTHING_H */
