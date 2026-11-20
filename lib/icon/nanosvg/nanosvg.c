/*
 * The vendored rasterizer, alone in its translation unit: the implementation
 * macros make the headers define their functions, and nothing else in this
 * library includes them with those macros set. `nanosvg/` is third-party code and
 * is built with its own warning flags (see `meson.build`).
 */

#define NANOSVG_IMPLEMENTATION
#include "nanosvg.h"

#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvgrast.h"
