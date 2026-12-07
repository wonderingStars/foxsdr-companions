#!/usr/bin/env python3
"""Tests of the tetravoice companion against OUR OWN stand-in speech libraries (never the real one).

SPDX-License-Identifier: GPL-2.0-or-later

    python -I test_tetravoice.py <tetravoice.exe> <stand-in.dll> <old stand-in.dll> <work folder>
"""
import base64
import ctypes
import json
import os
import struct
import subprocess
import sys
import threading
import time

EXE, LIB, OLD, WORK = sys.argv[1:5]
CREATE_NO_WINDOW = 0x08000000
RECORD = 152
FRAME, BAD, RESET = 1, 2, 3

checks = 0
failed = 0


def check(cond, what):
    global checks, failed
    checks += 1
    if not cond:
        failed += 1
        print("FAIL %s" % what)


def record(kind=FRAME, call=1, seq=0, bits=None, magic=b"TV", version=1):
    if bits is None:
        bits = bytes(137)
    return magic + struct.pack("<BBII", version, kind, call, seq) + bytes(bits) + bytes(3)


def start(library=LIB, mode=None, extra=None, args=None):
    env = dict(os.environ)
    env.pop("FOX_TV_STANDIN_MODE", None)
    if mode:
        env["FOX_TV_STANDIN_MODE"] = mode
    cmd = [EXE] + (args if args is not None else ["--foxsdr-helper", "1", "--format", "tetra-frames", "--rate", "8000"])
    if library is not None:
        cmd += ["--library", library]
    cmd += extra or []
    return subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            creationflags=CREATE_NO_WINDOW, env=env)


def run(data=b"", **kw):
    p = start(**kw)
    try:
        out, err = p.communicate(data, timeout=60)
    except subprocess.TimeoutExpired:
        p.kill()
        out, err = p.communicate()
        return None, out, err
    return p.returncode, out, err


def lines(out):
    objs = []
    for line in out.split(b"\n"):
        if line:
            try:
                objs.append(json.loads(line.decode("utf-8")))
            except ValueError:
                objs.append({"not-json": line[:80]})
    return objs


def events(out, kind):
    return [o for o in lines(out) if o.get("type") == kind]


def pcm(o):
    raw = base64.b64decode(o["pcm"])
    assert len(raw) == 480
    return struct.unpack("<240h", raw)


def code(out):
    e = events(out, "error")
    return e[0].get("code") if e else None


# ---- ready, one frame, bit order ----------------------------------------------------------------------------------
bits = [1 if (i * 7 + i // 5) % 3 == 0 else 0 for i in range(137)]
rc, out, err = run(record(FRAME, 5, 77, bits))
objs = lines(out)
check(rc == 0, "one frame: exit 0 (got %r %r)" % (rc, err[:200]))
check(bool(objs) and objs[0].get("helper") == "tetravoice" and objs[0].get("protocol") == 1
      and objs[0].get("licence") == "GPL-2.0-or-later" and objs[0].get("records") == 1, "hello line")
st = events(out, "status")
check(len(st) == 1 and st[0].get("state") == "ready" and st[0].get("library_version") == "2.6.15-standin", "ready status")
au = events(out, "audio")
check(len(au) == 1 and au[0].get("call") == 5 and au[0].get("seq") == 77, "one audio block, call and number echoed")
if au:
    s = pcm(au[0])
    check([1 if v > 0 else 0 for v in s[:137]] == bits, "the 137 bits reach the library in order, one per byte")
    check(s[137] == 1 and any(s[138:]), "first frame of the call, and sound")

# ---- a bad frame is concealed by the library, its bits not read ---------------------------------------------------
rc, out, err = run(record(BAD, 1, 0, bytes([9]) * 137))
au = events(out, "audio")
check(rc == 0 and len(au) == 1 and not any(pcm(au[0])[:137]) and not events(out, "error"), "bad frame: one concealed block")

# ---- two interleaved calls keep separate state, reset drops one of them -------------------------------------------
data = b""
for i in range(3):
    data += record(FRAME, 10, i) + record(FRAME, 11, i)
data += record(RESET, 10) + record(FRAME, 10, 3) + record(FRAME, 11, 3)
rc, out, err = run(data)
got = [(o["call"], o["seq"], pcm(o)[137]) for o in events(out, "audio")]
check(rc == 0, "interleaved: exit 0")
check(got == [(10, 0, 1), (11, 0, 1), (10, 1, 2), (11, 1, 2), (10, 2, 3), (11, 2, 3), (10, 3, 1), (11, 3, 4)],
      "separate state per call, reset restarts only that call: %r" % got)

# ---- many calls: the number of decoder states is bounded, the longest unused one goes -----------------------------
data = b"".join(record(FRAME, c, 0) for c in range(1, 10)) + record(FRAME, 9, 1) + record(FRAME, 1, 1)
rc, out, err = run(data)
got = [(o["call"], pcm(o)[137]) for o in events(out, "audio")]
check(rc == 0 and got[-2:] == [(9, 2), (1, 1)], "9th call evicts the oldest state: %r" % got[-3:])

# ---- one line out for each frame in -------------------------------------------------------------------------------
data = b"".join(record(BAD if i % 7 == 0 else FRAME, 1 + i % 3, i) for i in range(1000))
rc, out, err = run(data)
check(rc == 0 and [o["seq"] for o in events(out, "audio")] == list(range(1000)), "1000 in, 1000 out, in order")

# ---- end of input --------------------------------------------------------------------------------------------------
t = time.monotonic()
rc, out, err = run(b"")
check(rc == 0 and time.monotonic() - t < 5 and len(lines(out)) == 2, "empty input: hello, ready, exit 0")

# ---- the library cannot be used: plain words, exit 3 -------------------------------------------------------------
os.makedirs(WORK, exist_ok=True)


def refused(want, needle, label, **kw):
    rc, out, err = run(record(), **kw)
    e = events(out, "error")
    check(rc == 3, "%s: exit 3 (got %r)" % (label, rc))
    check(code(out) == want, "%s: code %s (got %r)" % (label, want, code(out)))
    check(bool(e) and needle in e[0].get("text", ""), "%s: says %r (got %r)" % (label, needle, e[:1]))
    check(not events(out, "audio") and not events(out, "status"), "%s: no sound, not ready" % label)
    check(bool(lines(out)) and lines(out)[0].get("helper") == "tetravoice", "%s: hello first" % label)


refused("library-missing", "not found", "missing file", library=os.path.join(WORK, "nowhere", "mbe-neo.dll"))
refused("library-missing", "--library", "no --library", library=None)


def fake_pe(path, machine, dll=True):
    h = bytearray(1024)
    h[0:2] = b"MZ"
    struct.pack_into("<I", h, 0x3C, 0x80)
    h[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHIIIHH", h, 0x84, machine, 0, 0, 0, 0, 0xF0, 0x2022 if dll else 0x0022)
    struct.pack_into("<H", h, 0x98, 0x20B if machine == 0x8664 else 0x10B)
    with open(path, "wb") as f:
        f.write(h)
    return path


refused("library-wrong-kind", "32-bit", "32-bit library", library=fake_pe(os.path.join(WORK, "x86.dll"), 0x14C))
refused("library-wrong-kind", "64-bit Windows library", "ARM library", library=fake_pe(os.path.join(WORK, "arm.dll"), 0xAA64))
with open(os.path.join(WORK, "text.dll"), "wb") as f:
    f.write(b"this is not a library\n" * 20)
refused("library-wrong-kind", "64-bit Windows library", "not a library", library=os.path.join(WORK, "text.dll"))
refused("library-wrong-kind", "64-bit Windows library", "a program, not a library", library=EXE)
refused("library-load-failed", "would not load", "damaged library", library=fake_pe(os.path.join(WORK, "damaged.dll"), 0x8664))
refused("library-no-tetra", "2.5.0", "older mbelib", library=OLD)

# ---- the library fails while decoding ------------------------------------------------------------------------------
rc, out, err = run(record(FRAME, 1, 4) + record(FRAME, 1, 5), mode="fault")
e = events(out, "error")
check(rc == 5 and code(out) == "library-fault" and bool(e) and "crashed" in e[0]["text"] and e[0].get("seq") == 4,
      "a crash inside the library is reported and ends the program: %r %r" % (rc, e[:1]))
check(not events(out, "audio"), "fault: no sound")
rc, out, err = run(record(FRAME, 1, 4) + record(FRAME, 1, 5), mode="error")
e = events(out, "error")
check(rc == 0 and [(x["code"], x["seq"]) for x in e] == [("decode-failed", 4), ("decode-failed", 5)],
      "an error from the library: one error record per frame, carries on: %r %r" % (rc, e))

# ---- malformed input ------------------------------------------------------------------------------------------------
for label, data in (("bad magic", record(magic=b"XX")), ("bad version", record(version=2)), ("bad kind", record(kind=9)),
                    ("truncated", record()[:100]), ("noise", bytes(range(256)) * 4)):
    rc, out, err = run(data + record())
    if label == "truncated":
        rc, out, err = run(data)
    check(rc == 4 and code(out) == "bad-record" and not events(out, "audio"), "%s: exit 4, bad-record (got %r %r)" % (label, rc, code(out)))
bits = bytearray(137)
bits[50] = 2
rc, out, err = run(record(FRAME, 1, 8, bits) + record(FRAME, 1, 9))
e = events(out, "error")
check(rc == 0 and [(x["code"], x["seq"]) for x in e] == [("bad-bits", 8)] and [o["seq"] for o in events(out, "audio")] == [9],
      "a bit that is not 0 or 1: one error record, the next frame is played")
rc, out, err = run(b"", args=["--foxsdr-helper", "1", "--format", "s16", "--rate", "8000"])
check(rc == 2 and b"format" in err, "a wrong --format")
rc, out, err = run(b"", args=["--foxsdr-helper", "1", "--format", "tetra-frames", "--rate", "48000"])
check(rc == 2 and b"--rate" in err, "a wrong --rate")
rc, out, err = run(b"", args=["--foxsdr-helper", "2", "--format", "tetra-frames"])
check(rc == 2 and b"protocol" in err, "a wrong protocol version")


# ---- 10,000 frames, one at a time, with no growth in memory ---------------------------------------------------------
class Counters(ctypes.Structure):
    _fields_ = [("cb", ctypes.c_uint32), ("faults", ctypes.c_uint32), ("peak_ws", ctypes.c_size_t), ("ws", ctypes.c_size_t),
                ("a", ctypes.c_size_t), ("b", ctypes.c_size_t), ("c", ctypes.c_size_t), ("d", ctypes.c_size_t),
                ("pagefile", ctypes.c_size_t), ("peak_pagefile", ctypes.c_size_t), ("private", ctypes.c_size_t)]


def private_bytes(p):
    psapi = ctypes.WinDLL("psapi")
    c = Counters()
    c.cb = ctypes.sizeof(c)
    ok = psapi.GetProcessMemoryInfo(ctypes.c_void_p(int(p._handle)), ctypes.byref(c), c.cb)
    return c.private if ok else 0


p = start()
watchdog = threading.Timer(120, p.kill)
watchdog.start()
p.stdout.readline()
p.stdout.readline()
base = 0
good = 0
for i in range(10000):
    p.stdin.write(record(FRAME, 1 + i % 20, i))
    p.stdin.flush()
    line = p.stdout.readline()
    if b'"audio"' in line and (b'"seq":%d,' % i) in line:
        good += 1
    if i == 200:
        base = private_bytes(p)
end = private_bytes(p)
p.stdin.close()
rc = p.wait(10)
watchdog.cancel()
check(good == 10000, "each frame is answered before the next is sent (nothing is held back): %d" % good)
check(base > 0 and end - base < 1_000_000, "no growth over 10,000 frames: %d -> %d bytes" % (base, end))
check(rc == 0, "exit 0 at end of input")

print("test_tetravoice: %d checks, %d failed" % (checks, failed))
sys.exit(1 if failed else 0)
