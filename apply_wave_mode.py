#!/usr/bin/env python3
"""
apply_wave_mode.py  --  adds wave mode to an hlsdk-portable checkout.

Run it from the root of the repository (the folder that contains dlls/ and
cl_dll/), with wavemode.cpp sitting in that same root folder or already in
dlls/:

    python3 apply_wave_mode.py

It makes the edits listed at the top of wavemode.cpp, and it is safe to run
twice (it skips edits that are already there). At the end it prints one line
per edit: ok, already done, or what to do by hand if it couldn't find the
spot.

UNTESTED against the current hlsdk-portable. The anchors it looks for are
the ones in the original Half-Life SDK; if one is missing the script says so
instead of guessing.
"""
import os
import re
import shutil
import sys

results = []


def read(path):
    with open(path, "r", encoding="utf-8", errors="replace", newline="") as f:
        return f.read()


def write(path, text):
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)


def edit(path, label, func):
    if not os.path.exists(path):
        results.append((label, "FAILED: file not found: " + path))
        return
    old = read(path)
    new = func(old)
    if new is None:
        results.append((label, "FAILED: could not find the spot in " + path))
    elif new == old:
        results.append((label, "already done"))
    else:
        write(path, new)
        results.append((label, "ok"))


def before_last_endif(text, add, marker):
    if marker in text:
        return text
    idx = text.rfind("#endif")
    if idx < 0:
        return None
    return text[:idx] + add + "\n" + text[idx:]


def after_last_include(text, add, marker):
    if marker in text:
        return text
    last = None
    for m in re.finditer(r"^[ \t]*#[ \t]*include[^\n]*\n", text, re.M):
        last = m
    if last is None:
        return None
    return text[: last.end()] + add + text[last.end():]


def before_function(text, pattern, add, marker):
    if marker in text:
        return text
    m = re.search(pattern, text)
    if not m:
        return None
    return text[: m.start()] + add + text[m.start():]


def after_open_brace(text, pattern, add, marker):
    if marker in text:
        return text
    m = re.search(pattern, text)
    if not m:
        return None
    brace = text.find("{", m.end())
    if brace < 0:
        return None
    eol = text.find("\n", brace)
    if eol < 0:
        return None
    return text[: eol + 1] + add + text[eol + 1:]


# ---- 0) the source file ----------------------------------------------------
if os.path.exists("dlls/wavemode.cpp"):
    results.append(("copy wavemode.cpp into dlls/", "already there"))
elif os.path.exists("wavemode.cpp"):
    shutil.copy("wavemode.cpp", "dlls/wavemode.cpp")
    results.append(("copy wavemode.cpp into dlls/", "ok"))
else:
    results.append(("copy wavemode.cpp into dlls/",
                    "FAILED: put wavemode.cpp in this folder or in dlls/"))

# ---- 1) the cvar -----------------------------------------------------------
edit("dlls/game.h", "game.h: extern cvar",
     lambda t: before_last_endif(t, "extern cvar_t wave_mode;\n",
                                 "extern cvar_t wave_mode;"))

edit("dlls/game.cpp", "game.cpp: define cvar",
     lambda t: before_function(
         t, r"void\s+GameDLLInit\s*\(",
         'cvar_t wave_mode = { "wave_mode", "0", FCVAR_SERVER };\n\n',
         'cvar_t wave_mode ='))

edit("dlls/game.cpp", "game.cpp: register cvar",
     lambda t: after_open_brace(
         t, r"void\s+GameDLLInit\s*\(",
         "\tCVAR_REGISTER( &wave_mode );\n",
         "CVAR_REGISTER( &wave_mode );"))

# ---- 2) precache ------------------------------------------------------------
edit("dlls/world.cpp", "world.cpp: prototype",
     lambda t: after_last_include(t, "\nvoid WavePrecache( void );\n",
                                  "void WavePrecache( void );"))

edit("dlls/world.cpp", "world.cpp: call WavePrecache()",
     lambda t: after_open_brace(
         t, r"void\s+CWorld\s*::\s*Precache\s*\(",
         "\tWavePrecache();\n",
         "WavePrecache();"))

# ---- 3) create the mode entity ----------------------------------------------
edit("dlls/client.cpp", "client.cpp: prototype",
     lambda t: after_last_include(t, "\nvoid WaveCreate( void );\n",
                                  "void WaveCreate( void );"))

edit("dlls/client.cpp", "client.cpp: call WaveCreate()",
     lambda t: after_open_brace(
         t, r"void\s+ServerActivate\s*\(",
         "\tWaveCreate();\n",
         "WaveCreate();"))


# ---- 4) CMake source list (if it has one) -----------------------------------
def add_to_cmake(text):
    if "wavemode.cpp" in text:
        return text
    if not re.search(r"\bworld\.cpp\b", text):
        return None
    return re.sub(r"\bworld\.cpp\b", "world.cpp\n\twavemode.cpp", text, count=1)


if os.path.exists("dlls/CMakeLists.txt"):
    old = read("dlls/CMakeLists.txt")
    new = add_to_cmake(old)
    if new is None:
        results.append(("dlls/CMakeLists.txt",
                        "no explicit source list found (fine if it globs *.cpp)"))
    elif new == old:
        results.append(("dlls/CMakeLists.txt", "already done"))
    else:
        write("dlls/CMakeLists.txt", new)
        results.append(("dlls/CMakeLists.txt", "ok"))
else:
    results.append(("dlls/CMakeLists.txt", "not found (skipped)"))

# ---- report -------------------------------------------------------------------
print()
width = max(len(label) for label, _ in results)
failed = False
for label, status in results:
    print("  %-*s  %s" % (width, label, status))
    if status.startswith("FAILED"):
        failed = True
print()
if failed:
    print("Some edits failed. Make them by hand using the INTEGRATION section")
    print("at the top of wavemode.cpp, or send me the lines above.")
    sys.exit(1)
print("All edits are in place.")
