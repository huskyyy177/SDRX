"""Inspect one block from a running SDRX --iq-shm KEY publisher (Windows x64)."""
import argparse
import ctypes
from ctypes import wintypes
import math
import mmap
import re
import struct
import time


HEADER_BYTES = 64
SLOTS = 32
FRAMES = 4096
SLOT_BYTES = 64 + FRAMES * 8
RING_BYTES = HEADER_BYTES + SLOTS * SLOT_BYTES


def read_block(ring):
    """Return a consistent CF32 byte snapshot and its metadata, or None while busy."""
    magic, version, slots, stride, capacity, sequence = struct.unpack_from('<8s4IQ', ring)
    if magic != b'SDRXIQ1\0' or (version, slots, stride, capacity) != (1, SLOTS, SLOT_BYTES, FRAMES):
        raise ValueError('Unrecognized SDRX IQ header')
    if not sequence:
        return None
    base = HEADER_BYTES + (sequence - 1) % slots * stride
    guard, session, rate, center, count = struct.unpack_from('<QQddI', ring, base)
    if guard != 2 * sequence or not 0 < count <= capacity:
        return None
    data = ring[base + 64:base + 64 + count * 8]
    if struct.unpack_from('<Q', ring, base)[0] != guard:
        return None
    return sequence, session, rate, center, data


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('key')
    key = ap.parse_args().key
    if not re.fullmatch(r'[a-zA-Z0-9_-]{1,64}', key):
        ap.error('Expected a 1–64 character SDRX mapping key')
    name = 'Local\\SDRX-IQ-' + key
    kernel = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel.OpenFileMappingW.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.LPCWSTR)
    kernel.OpenFileMappingW.restype = wintypes.HANDLE
    kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
    handle = kernel.OpenFileMappingW(4, False, name)  # FILE_MAP_READ; open an existing producer only
    if not handle:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        with mmap.mmap(-1, RING_BYTES, tagname=name, access=mmap.ACCESS_READ) as ring:
            deadline = time.monotonic() + 5
            while time.monotonic() < deadline:
                block = read_block(ring)
                if block is not None:
                    seq, session, rate, center, data = block
                    rms = math.sqrt(sum(i*i + q*q for i, q in struct.iter_unpack('<ff', data)) / (len(data)//8))
                    print(f'session={session} sequence={seq} rate={rate:g} center={center:g} frames={len(data)//8} complex_rms={rms:.6f}')
                    return
                time.sleep(.005)
            raise TimeoutError('No complete IQ block available')
    finally:
        kernel.CloseHandle(handle)


if __name__ == '__main__':
    main()
