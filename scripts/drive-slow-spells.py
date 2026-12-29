"""Time small uncached reads from a folder's big files and print any spells where the drive goes slow.

    .venv/Scripts/python.exe scripts/drive-slow-spells.py "F:/Steam/steamapps/common/Space Marine 2" 60

Read-only. Windows only. Why it exists: docs/FREEZES_2026-12-28.md.
"""
import ctypes
import os
import random
import sys
import time
from ctypes import wintypes

BLOCK = 128 * 1024
SLOW_MS = 15.0


def spells(reads, slow_ms=SLOW_MS, gap_s=0.5):
    """Group slow (time, ms) reads less than gap_s apart into [start, end, count]."""
    out = []
    for at, ms in reads:
        if ms <= slow_ms:
            continue
        if out and at - out[-1][1] < gap_s:
            out[-1][1] = at
            out[-1][2] += 1
        else:
            out.append([at, at, 1])
    return out


def big_files(root, smallest=64 << 20):
    for folder, _, names in os.walk(root):
        for name in names:
            path = os.path.join(folder, name)
            size = os.path.getsize(path)
            if size > smallest:
                yield path, size


def measure(root, seconds):
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    k.CreateFileW.restype = wintypes.HANDLE
    k.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                              wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    k.ReadFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                           ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    k.SetFilePointerEx.argtypes = [wintypes.HANDLE, ctypes.c_longlong, ctypes.c_void_p, wintypes.DWORD]
    k.VirtualAlloc.restype = ctypes.c_void_p
    k.VirtualAlloc.argtypes = [ctypes.c_void_p, ctypes.c_size_t, wintypes.DWORD, wintypes.DWORD]
    buffer = k.VirtualAlloc(None, BLOCK, 0x3000, 4)  # page-aligned, as uncached reads need
    files = list(big_files(root))
    if not files:
        raise SystemExit(f"no files over 64 MB under {root}")
    sizes = [size for _, size in files]
    handles, reads, start = {}, [], time.time()
    while time.time() - start < seconds:
        path, size = random.choices(files, sizes)[0]
        if path not in handles:
            # GENERIC_READ, share all, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING
            handles[path] = k.CreateFileW(path, 0x80000000, 7, None, 3, 0x20000000, None)
            if handles[path] == wintypes.HANDLE(-1).value:
                raise ctypes.WinError(ctypes.get_last_error())
        k.SetFilePointerEx(handles[path], random.randrange((size - BLOCK) // BLOCK) * BLOCK, None, 0)
        got, at, t = wintypes.DWORD(), time.time(), time.perf_counter()
        if not k.ReadFile(handles[path], buffer, BLOCK, ctypes.byref(got), None):
            raise ctypes.WinError(ctypes.get_last_error())
        reads.append((at, (time.perf_counter() - t) * 1000))
        time.sleep(0.005)  # light load: the drive is never saturated by this
    return reads


if __name__ == "__main__":
    result = measure(sys.argv[1], float(sys.argv[2]) if len(sys.argv) > 2 else 60)
    ordered = sorted(ms for _, ms in result)
    print(f"{len(ordered)} reads, median {ordered[len(ordered) // 2]:.2f} ms, worst {ordered[-1]:.1f} ms")
    found = spells(result)
    for first, last, count in found:
        print(f"slow from {time.strftime('%H:%M:%S', time.localtime(first))} for {last - first:.1f} s, {count} reads")
    if not found:
        print("no slow spells")
