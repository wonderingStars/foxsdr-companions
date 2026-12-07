# tetravoice

TETRA speech frames in on standard input, 8 kHz sound out on standard output. The speech decoding is done by a
library **you install yourself**: [mbelib-neo](https://github.com/arancormonk/mbelib-neo), version 2.5.0 or newer
(file `mbe-neo.dll`, 64-bit). This program loads it at run time.

This program contains **no speech codec, no ETSI table and no ETSI code**, and it does not supply the library. It
decrypts nothing. The FoxSDR TETRA Monitor sends it speech from unencrypted calls only.

Licence: GPL-2.0-or-later (`LICENSE`). Windows x64.

```
tetravoice --foxsdr-helper 1 --format tetra-frames [--rate 8000] --library <path to mbe-neo.dll>
tetravoice --foxsdr-helper-info | --version | --help
```

## Input: records of 152 bytes

| Offset | Size | Field |
|---|---|---|
| 0 | 2 | `T` `V` |
| 2 | 1 | record version, 1 |
| 3 | 1 | kind: 1 speech frame, 2 bad or lost frame, 3 reset |
| 4 | 4 | call number, little-endian (chosen by the sender) |
| 8 | 4 | frame number, little-endian (echoed in the answer) |
| 12 | 137 | one speech frame, one byte per bit (0 or 1), B1 first (EN 300 395-2 table 3: the speech encoder's output order) |
| 149 | 3 | zero |

* Each **call number** has its own decoder state, so two calls never share any. A **reset** record drops the state of
  its call; the next frame with that number starts from new. At most 8 calls are kept; the longest unused one makes room.
* A **bad frame** record asks the library to cover a lost frame (30 ms); its bit bytes are not looked at.

## Output: JSON Lines

The hello line, then one `status` line (`state` `ready`, `library_version`), then for every frame record exactly one
line, in order:

```
{"type":"audio","call":1,"seq":7,"pcm":"<base64 of 480 bytes: 240 samples, 16-bit little-endian, 8000 Hz mono>"}
{"type":"error","code":"decode-failed","call":1,"seq":8,"text":"..."}
```

A reset record gives no line. Nothing is queued: one record is read and answered before the next is read.

## When it cannot work

| `code` | Meaning | Exit |
|---|---|---|
| `library-missing` | no `--library`, or no such file | 3 |
| `library-wrong-kind` | a 32-bit library, or not a 64-bit Windows library at all | 3 |
| `library-load-failed` | Windows would not load it (error 126 usually means the Microsoft Visual C++ Redistributable, x64, is missing) | 3 |
| `library-no-tetra` | a library without the TETRA decoder (another or an older mbelib) | 3 |
| `library-fault` | the library crashed | 5 |
| `decode-failed`, `no-decoder`, `bad-bits` | one frame could not be decoded; it carries on | |
| `bad-record` | the input is not records of this version | 4 |

The exit code is 0 at the end of the input and 2 for a wrong command line.

## Tests

`test/test_tetravoice.py` drives the built program with our own stand-in libraries (`standin/`), which contain no
codec: a "decoded" block there is a pattern that shows which bits arrived and how many frames that call's state has
seen. **These tests load no real mbelib-neo.** What was tried (2026-12-07): the stand-in library in the tests;
by hand the real mbelib-neo 2.6.15 on a recording of a real cell, off line and in a FoxSDR window; no live signal.
