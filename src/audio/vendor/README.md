# Vendored audio decoders (`src/audio/vendor`)

These files are third-party, unmodified, public-domain single-file decoders. They are compiled
as part of `src/audio/audio_decode.cpp` (which `#include`s them with compiler warnings
suppressed), so the build needs no extra source file or import library.

| File | Project / source | License | Used for |
|---|---|---|---|
| `stb_vorbis.c` | https://github.com/nothings/stb (`stb_vorbis.c`, v1.25, fetched 2026-12-27) | Public Domain / MIT (dual) | Ogg Vorbis decoding (reference used a Vorbis decoder) |
| `minimp3.h` | https://github.com/lieff/minimp3 (`minimp3.h`, fetched 2026-12-27) | CC0 1.0 Public Domain Dedication | MPEG Layer I/II/III decoding, incl. raw MP3 frames in `.wav` / `.ogg` files (reference used an MP3 decoder) |

RIFF WAVE decoding is implemented directly in `src/audio/audio_decode.cpp` (no third-party code).
