# UPSTREAM.md: what the tetravoice helper is built from

## No upstream code

`tetravoice` is our own program. **No source file, table or binary of any other project is in this folder**, and none
is fetched by the build.

| | |
| --- | --- |
| Library it loads at run time (installed by the user) | mbelib-neo, https://github.com/arancormonk/mbelib-neo, GPL-2.0-or-later |
| First published release with the TETRA speech decoder | v2.5.0 (pull request 129, merged 2026-10-15). Latest seen on 2026-12-07: v2.6.15 |
| What we use of it | five exported C functions: `mbe_versionString`, `mbe_tetraDecoderAlloc`, `mbe_tetraDecoderFree`, `mbe_tetraDecodeFrame` (and `mbe_tetraDecoderReset`, which the stand-in exports but the helper does not need: a reset frees the call's context) |
| Declarations | written by hand in `src/main.cpp` from the published header `include/mbelib-neo/mbelib.h`; no header is copied |
| Frame order | the 137 bits are passed through unchanged, B1 first, which is the order the library documents (`docs/tetra-acelp.md`) and EN 300 395-2 table 3 gives |
| ETSI material | none here. The library's own `LICENSES/LicenseRef-ETSI-EN-300-395-2-data.txt` records an open question about the permission for the codec tables it contains. We neither ship nor fetch the library |

`LICENSE` is the GNU GPL version 2 text; this helper is GPL-2.0-or-later.

## Stand-in libraries (`standin/`)

Ours, for the tests. `standin_codec.cpp` exports the same five names and "decodes" nothing: it writes a pattern.
`standin_old.cpp` exports only the version function, as an mbelib without TETRA would.
