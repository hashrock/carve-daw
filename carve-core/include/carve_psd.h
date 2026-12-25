// A character drawn in layers, from a Photoshop file (carve-core/src/psd), for
// carve-daw's src/visual. Implemented in src/ffi_psd.rs; keep the two in step.
// None of it is for the audio thread; any thread else, and several at once.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// An opened file. Never changed once made.
typedef struct CarvePsd CarvePsd;

// NULL, with the reason in err, for a file it cannot read. The bytes are copied.
CarvePsd* carve_psd_open (const uint8_t* bytes, size_t len, char* err, size_t err_len);
void carve_psd_free (CarvePsd*);

int carve_psd_width (const CarvePsd*);
int carve_psd_height (const CarvePsd*);
int carve_psd_layers (const CarvePsd*);

// What of a layer is not drawn as Photoshop would (CarvePsdLayer::unsupported).
enum
{
    carve_psd_adjustment = 1,
    carve_psd_effects = 2,
    carve_psd_fill = 4,
    carve_psd_dissolve = 8,
    carve_psd_compression = 16
};

// A layer or a group, from the back to the front; a group comes after what is
// in it. The name is the file's, as long as that is open: UTF-8, or in the
// writer's own code page when name_is_utf8 is false.
typedef struct CarvePsdLayer
{
    const uint8_t* name;
    size_t name_len;
    int parent;             // the group it is in, -1 for none
    int left, top, width, height;
    uint32_t unsupported;
    bool name_is_utf8;
    bool is_group;
} CarvePsdLayer;

bool carve_psd_layer (const CarvePsd*, int i, CarvePsdLayer* out);

// Which layers are shown, one bool for each: as the file was saved, by the
// marks PSDTool reads in the names (src/psd/show.rs).
void carve_psd_shown_at_first (const CarvePsd*, bool* shown);
// Shows a layer and the groups it is in, instead of the other ones marked as
// choices beside them (*name). Whatever else is in the way stays.
void carve_psd_choose (const CarvePsd*, bool* shown, int layer);

// The picture with these layers shown, from (left, top) of the canvas, inside
// it: `width` pixels a row, `stride` pixels from one row to the next, each a
// native 0xAARRGGBB multiplied by its alpha, in sRGB. False when it cannot be.
bool carve_psd_paint (const CarvePsd*, const bool* shown, int left, int top, int width, int height,
                      uint32_t* out, int stride);

#ifdef __cplusplus
}
#endif
