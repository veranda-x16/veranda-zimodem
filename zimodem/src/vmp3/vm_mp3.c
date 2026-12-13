/* vmp3's MP3 decoder: minimp3 (minimp3/minimp3.h, by lieff, CC0 1.0:
   minimp3/LICENSE), its implementation compiled here, unchanged, without
   its x86 and ARM vector code (the ESP32 has neither; the PC's build the
   same code). */
#define MINIMP3_IMPLEMENTATION
#define MINIMP3_NO_SIMD
#include "minimp3/minimp3.h"
