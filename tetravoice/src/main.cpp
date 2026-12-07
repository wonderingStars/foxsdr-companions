/* tetravoice: TETRA speech frames on standard input, 8 kHz sound on standard output, decoded by a speech
 * library that THE USER installed (mbelib-neo, file mbe-neo.dll), loaded at run time.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * This program contains no speech codec, no ETSI table and no ETSI code, and it decrypts nothing: whoever
 * feeds it decides what is sent, and the FoxSDR TETRA Monitor sends unencrypted speech only.
 *
 *   tetravoice --foxsdr-helper 1 --format tetra-frames [--rate 8000] --library <path to mbe-neo.dll>
 *
 * INPUT: records of 152 bytes (README.md): 'T' 'V', version 1, kind (1 speech frame, 2 bad frame,
 * 3 reset), call number (u32 LE), frame number (u32 LE), 137 bytes of one bit each (B1 first,
 * EN 300 395-2 table 3), 3 spare bytes.
 * OUTPUT: one JSON object per line (docs/DESIGN.md). A speech or bad frame gives exactly one line, either
 * `audio` (240 samples, 16-bit little-endian, base64) or `error`. A reset gives none. Nothing is queued:
 * one record is read, answered and written before the next is read, and nothing is allocated per frame.
 * EXIT: 0 end of input; 2 bad command line; 3 the library cannot be used; 4 malformed input;
 * 5 the library crashed. */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "helper_manifest.h"

namespace {

const char *const kName = "tetravoice";
const char *const kVersion = "0.1.0";
const char *const kLicence = "GPL-2.0-or-later";
const char *const kSource = "https://github.com/wonderingStars/foxsdr-companions";

const int kFrameBits = 137;
const int kFrameSamples = 240;
const int kRecordBytes = 152;
const int kBitsAt = 12;
enum { kKindFrame = 1, kKindBad = 2, kKindReset = 3 };
enum { kExitOk = 0, kExitUsage = 2, kExitLibrary = 3, kExitInput = 4, kExitFault = 5 };

/* ---- the library's published C interface (mbelib-neo include/mbelib-neo/mbelib.h, v2.5.0 and later).
 * These declarations are ours; the library is GPL-2.0-or-later and is not part of this program. -------- */
struct mbe_tetra_decoder;
typedef const char *(*VersionFn)(void);
typedef mbe_tetra_decoder *(*AllocFn)(void);
typedef void (*FreeFn)(mbe_tetra_decoder *);
typedef int (*DecodeFn)(mbe_tetra_decoder *, const uint8_t *, int, int16_t *);

struct Library {
    VersionFn version = nullptr;
    AllocFn alloc = nullptr;
    FreeFn release = nullptr;
    DecodeFn decode = nullptr;
};

/* ---- output ------------------------------------------------------------------------------------------ */
void put(const char *s, size_t n) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    while (n > 0) {
        DWORD w = 0;
        if (!WriteFile(h, s, static_cast<DWORD>(n), &w, nullptr) || w == 0) ExitProcess(kExitOk); /* the reader has gone */
        s += w;
        n -= w;
    }
}

/* A version string from the library, made safe for the inside of a JSON string. */
std::string jsonText(const char *s) {
    std::string out;
    for (size_t i = 0; s != nullptr && s[i] != '\0' && i < 60; ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += static_cast<char>(c);
        } else {
            out += (c < 0x20 || c > 0x7E) ? ' ' : static_cast<char>(c);
        }
    }
    return out;
}

void putError(const char *code, const char *text, bool haveFrame = false, uint32_t call = 0, uint32_t seq = 0) {
    char line[512];
    int n;
    if (haveFrame)
        n = snprintf(line, sizeof line, "{\"type\":\"error\",\"code\":\"%s\",\"call\":%u,\"seq\":%u,\"text\":\"%s\"}\n", code, call, seq,
                     text);
    else
        n = snprintf(line, sizeof line, "{\"type\":\"error\",\"code\":\"%s\",\"text\":\"%s\"}\n", code, text);
    if (n > 0) put(line, static_cast<size_t>(n) < sizeof line ? static_cast<size_t>(n) : sizeof line - 1);
    fprintf(stderr, "tetravoice: %s: %s\n", code, text);
}

void putAudio(uint32_t call, uint32_t seq, const int16_t *pcm) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char line[800];
    int n = snprintf(line, sizeof line, "{\"type\":\"audio\",\"call\":%u,\"seq\":%u,\"pcm\":\"", call, seq);
    unsigned char raw[kFrameSamples * 2];
    for (int i = 0; i < kFrameSamples; ++i) {
        const uint16_t v = static_cast<uint16_t>(pcm[i]);
        raw[2 * i] = static_cast<unsigned char>(v & 0xFF);
        raw[2 * i + 1] = static_cast<unsigned char>(v >> 8);
    }
    for (int i = 0; i < kFrameSamples * 2; i += 3) { /* 480 bytes: a whole number of triples */
        const uint32_t t = (uint32_t(raw[i]) << 16) | (uint32_t(raw[i + 1]) << 8) | raw[i + 2];
        line[n++] = kB64[(t >> 18) & 63];
        line[n++] = kB64[(t >> 12) & 63];
        line[n++] = kB64[(t >> 6) & 63];
        line[n++] = kB64[t & 63];
    }
    memcpy(line + n, "\"}\n", 3);
    put(line, static_cast<size_t>(n + 3));
}

/* ---- loading ------------------------------------------------------------------------------------------ */
/* What the file's own header says is wrong with it, or null for a 64-bit Windows library. Read before
 * LoadLibrary, so that a wrong file gets words that say what it is. */
const char *wrongKind(const wchar_t *path) {
    FILE *f = nullptr;
    if (_wfopen_s(&f, path, L"rb") != 0 || f == nullptr) return "cannot be opened";
    unsigned char h[4096] = {0};
    const size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    const char *const notOne = "is not a 64-bit Windows library";
    if (n < 0x40 || h[0] != 'M' || h[1] != 'Z') return notOne;
    const uint32_t at = h[0x3C] | (h[0x3D] << 8) | (h[0x3E] << 16) | (uint32_t(h[0x3F]) << 24);
    if (at > n || n - at < 26 || memcmp(h + at, "PE\0\0", 4) != 0) return notOne;
    const unsigned machine = h[at + 4] | (h[at + 5] << 8);
    const unsigned traits = h[at + 22] | (h[at + 23] << 8);
    if (machine == IMAGE_FILE_MACHINE_I386) return "is a 32-bit library; the 64-bit one is needed";
    if (machine != IMAGE_FILE_MACHINE_AMD64 || (traits & IMAGE_FILE_DLL) == 0) return notOne;
    return nullptr;
}

bool loadSpeechLibrary(const wchar_t *given, Library *lib) {
    wchar_t full[2048];
    const DWORD n = GetFullPathNameW(given, 2048, full, nullptr);
    const DWORD at = (n == 0 || n >= 2048) ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(full);
    if (at == INVALID_FILE_ATTRIBUTES || (at & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        putError("library-missing", "the speech library file was not found");
        return false;
    }
    if (const char *why = wrongKind(full)) {
        const std::string text = std::string("the speech library file ") + why;
        putError("library-wrong-kind", text.c_str());
        return false;
    }
    /* the files the library itself needs are looked for beside it and in Windows, nowhere else */
    const HMODULE m = LoadLibraryExW(full, nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (m == nullptr) {
        const DWORD e = GetLastError();
        char text[256];
        snprintf(text, sizeof text, "the speech library would not load (Windows error %lu)%s", static_cast<unsigned long>(e),
                 e == ERROR_MOD_NOT_FOUND ? ": a file it needs is missing, usually the Microsoft Visual C++ Redistributable (x64)" : "");
        putError("library-load-failed", text);
        return false;
    }
    lib->version = reinterpret_cast<VersionFn>(GetProcAddress(m, "mbe_versionString"));
    lib->alloc = reinterpret_cast<AllocFn>(GetProcAddress(m, "mbe_tetraDecoderAlloc"));
    lib->release = reinterpret_cast<FreeFn>(GetProcAddress(m, "mbe_tetraDecoderFree"));
    lib->decode = reinterpret_cast<DecodeFn>(GetProcAddress(m, "mbe_tetraDecodeFrame"));
    if (lib->alloc == nullptr || lib->release == nullptr || lib->decode == nullptr) {
        putError("library-no-tetra",
                 "this library has no TETRA speech decoder (it is another or an older mbelib): mbelib-neo 2.5.0 or newer is needed");
        return false;
    }
    return true;
}

/* ---- the calls into the library, each guarded: a crash there is reported, not a Windows box ------------- */
bool guardedVersion(VersionFn fn, char *out, size_t cap) {
    __try {
        const char *v = fn != nullptr ? fn() : nullptr;
        size_t i = 0;
        for (; v != nullptr && v[i] != '\0' && i + 1 < cap; ++i) out[i] = v[i];
        out[i] = '\0';
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedAlloc(AllocFn fn, mbe_tetra_decoder **out) {
    __try {
        *out = fn();
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedDecode(DecodeFn fn, mbe_tetra_decoder *d, const uint8_t *bits, int bad, int16_t *pcm, int *rc) {
    __try {
        *rc = fn(d, bits, bad, pcm);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool guardedRelease(FreeFn fn, mbe_tetra_decoder *d) {
    __try {
        fn(d);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

/* ---- one decoder context per call, at most kCalls of them; the longest unused one makes room. A reset
 * frees the call's context, so the next frame of that number starts from a new one. ------------------- */
const int kCalls = 8;
struct Call {
    uint32_t id = 0;
    mbe_tetra_decoder *dec = nullptr;
    uint64_t used = 0;
};

void fault(uint32_t call, uint32_t seq) {
    putError("library-fault", "the speech library crashed while decoding", true, call, seq);
    TerminateProcess(GetCurrentProcess(), kExitFault); /* its state is not to be trusted, nor its unload */
}

/* ---- input --------------------------------------------------------------------------------------------- */
/* 1: a whole record; 0: end of input between records; -1: the input stopped inside one. */
int readRecord(unsigned char *rec) {
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    int have = 0;
    while (have < kRecordBytes) {
        DWORD got = 0;
        if (!ReadFile(h, rec + have, static_cast<DWORD>(kRecordBytes - have), &got, nullptr) || got == 0) return have == 0 ? 0 : -1;
        have += static_cast<int>(got);
    }
    return 1;
}

uint32_t le32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }

int usage(const char *why) {
    fprintf(stderr, "tetravoice: %s\n", why);
    fprintf(stderr, "usage: tetravoice --foxsdr-helper 1 --format tetra-frames [--rate 8000] --library <path to mbe-neo.dll>\n");
    return kExitUsage;
}

int run(int argc, wchar_t **argv) {
    const wchar_t *library = nullptr, *format = nullptr, *protocol = nullptr, *rate = nullptr;
    for (int i = 1; i < argc; ++i) {
        const std::wstring a = argv[i];
        const bool more = i + 1 < argc;
        if (a == L"--foxsdr-helper-info") {
            put(HELPER_MANIFEST_JSON, strlen(HELPER_MANIFEST_JSON));
            return kExitOk;
        }
        if (a == L"--version") {
            printf("%s %s (%s)\n", kName, kVersion, kLicence);
            return kExitOk;
        }
        if (a == L"--help") {
            printf("%s %s: TETRA speech frames in, 8 kHz sound out, through a speech library you install (mbelib-neo).\n"
                   "It contains no codec and decrypts nothing. Licence %s.\n", kName, kVersion, kLicence);
            return kExitOk;
        }
        if (a == L"--foxsdr-helper" && more) protocol = argv[++i];
        else if (a == L"--format" && more) format = argv[++i];
        else if (a == L"--rate" && more) rate = argv[++i];
        else if (a == L"--library" && more) library = argv[++i];
        else return usage("unknown or incomplete option");
    }
    if (protocol == nullptr || wcscmp(protocol, L"1") != 0) return usage("only protocol version 1 (--foxsdr-helper 1)");
    if (format == nullptr || wcscmp(format, L"tetra-frames") != 0) return usage("unsupported --format (tetra-frames only)");
    if (rate != nullptr && wcscmp(rate, L"8000") != 0) return usage("--rate is the output rate and is 8000");

    char hello[400];
    const int hn = snprintf(hello, sizeof hello,
                            "{\"helper\":\"%s\",\"version\":\"%s\",\"protocol\":1,\"licence\":\"%s\",\"source\":\"%s\",\"records\":1}\n",
                            kName, kVersion, kLicence, kSource);
    put(hello, static_cast<size_t>(hn));

    if (library == nullptr) {
        putError("library-missing", "no speech library was named (--library <path>)");
        return kExitLibrary;
    }
    Library lib;
    if (!loadSpeechLibrary(library, &lib)) return kExitLibrary;
    char version[64] = {0};
    if (!guardedVersion(lib.version, version, sizeof version)) {
        putError("library-fault", "the speech library crashed when asked its version");
        return kExitFault;
    }
    const std::string v = jsonText(version);
    char ready[300];
    const int rn = snprintf(ready, sizeof ready,
                            "{\"type\":\"status\",\"state\":\"ready\",\"library_version\":\"%s\",\"text\":\"speech library loaded\"}\n",
                            v.c_str());
    put(ready, static_cast<size_t>(rn));

    Call calls[kCalls];
    uint64_t clock = 0;
    unsigned char rec[kRecordBytes];
    int16_t pcm[kFrameSamples];
    for (;;) {
        const int r = readRecord(rec);
        if (r == 0) break;
        const unsigned kind = r > 0 ? rec[3] : 0;
        if (r < 0 || rec[0] != 'T' || rec[1] != 'V' || rec[2] != 1 || kind < kKindFrame || kind > kKindReset) {
            putError("bad-record", r < 0 ? "the input ended inside a record" : "the input is not a speech frame record of version 1");
            return kExitInput;
        }
        const uint32_t id = le32(rec + 4), seq = le32(rec + 8);
        Call *call = nullptr, *oldest = &calls[0];
        for (Call &c : calls) {
            if (c.dec != nullptr && c.id == id) call = &c;
            if (c.used < oldest->used) oldest = &c;
        }
        if (kind == kKindReset) {
            if (call != nullptr) {
                if (!guardedRelease(lib.release, call->dec)) fault(id, seq);
                *call = Call();
            }
            continue;
        }
        const int bad = kind == kKindBad ? 1 : 0;
        const uint8_t *bits = rec + kBitsAt;
        if (!bad) {
            bool ok = true;
            for (int i = 0; i < kFrameBits; ++i) ok = ok && bits[i] <= 1;
            if (!ok) {
                putError("bad-bits", "a speech frame holds something other than 0 and 1", true, id, seq);
                continue;
            }
        }
        if (call == nullptr) {
            if (oldest->dec != nullptr && !guardedRelease(lib.release, oldest->dec)) fault(id, seq);
            *oldest = Call();
            if (!guardedAlloc(lib.alloc, &oldest->dec)) fault(id, seq);
            if (oldest->dec == nullptr) {
                putError("no-decoder", "the speech library could not start a decoder", true, id, seq);
                continue;
            }
            oldest->id = id;
            call = oldest;
        }
        call->used = ++clock;
        int rc = 0;
        if (!guardedDecode(lib.decode, call->dec, bits, bad, pcm, &rc)) fault(id, seq);
        if (rc != 0) {
            char text[96];
            snprintf(text, sizeof text, "the speech library refused the frame (code %d)", rc);
            putError("decode-failed", text, true, id, seq);
            continue;
        }
        putAudio(id, seq, pcm);
    }
    for (Call &c : calls)
        if (c.dec != nullptr) guardedRelease(lib.release, c.dec);
    return kExitOk;
}

}  // namespace

int wmain(int argc, wchar_t **argv) {
    /* a wrong or damaged library must never raise a Windows box */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    return run(argc, argv);
}
