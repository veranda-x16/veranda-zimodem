/* (vpic) the part of miniz 3.0.2 that vpic uses: its inflate (tinfl),
   unchanged, its names given a vp_ prefix so that they never meet the
   ESP32 ROM's own tinfl. miniz: MIT licence (LICENSE in this folder). */
#ifndef VP_MINIZ_H
#define VP_MINIZ_H
#define MINIZ_NO_STDIO
#define MINIZ_NO_TIME
#define MINIZ_NO_DEFLATE_APIS
#define MINIZ_NO_ARCHIVE_APIS
#define MINIZ_NO_ZLIB_APIS
#define tinfl_decompress vp_tinfl_decompress
#define tinfl_decompress_mem_to_heap vp_tinfl_decompress_mem_to_heap
#define tinfl_decompress_mem_to_mem vp_tinfl_decompress_mem_to_mem
#define tinfl_decompress_mem_to_callback vp_tinfl_decompress_mem_to_callback
#define tinfl_decompressor_alloc vp_tinfl_decompressor_alloc
#define tinfl_decompressor_free vp_tinfl_decompressor_free
#define miniz_def_alloc_func vp_miniz_def_alloc_func
#define miniz_def_free_func vp_miniz_def_free_func
#define miniz_def_realloc_func vp_miniz_def_realloc_func
#include "miniz_common.h"
#include "miniz_tinfl.h"
#endif
