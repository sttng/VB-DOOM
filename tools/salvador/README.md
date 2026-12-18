# salvador

The ZX0 packer the WAD builder uses: the C sources of salvador v1.4.2 by
Emmanuel Marty (github.com/emmanuel-marty/salvador, commit 1662b62),
unchanged, with the parts of libdivsufsort it builds. Left out: the Visual
Studio project, the decompressors in assembly, libdivsufsort's examples and
CMake files.

`make salvador` builds `build/salvador`, which `tools/mk32xvbwad.py` uses.

Licences: zlib (`LICENSE.zlib.md`), `src/matchfinder.c` CC0
(`LICENSE.cc0.md`), libdivsufsort MIT (`src/libdivsufsort/LICENSE`).
