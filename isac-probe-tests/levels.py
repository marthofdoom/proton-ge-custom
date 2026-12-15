#!/usr/bin/env python3
# levels.py WAV [NAME...]: per-channel RMS level (dBFS) of the part of a float32 WAV capture that carries signal.
# Prints one line: "ch=level ..." for the channels above -90 dBFS, plus the active duration.
# With --edges also prints the largest sample-to-sample step per channel (click detector).
import sys, struct
import numpy as np

def read_wav(path):
    d = open(path, 'rb').read()
    pos, fmt, data = 12, None, None
    while pos + 8 <= len(d):
        cid, size = d[pos:pos + 4], struct.unpack('<I', d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + size]
        if cid == b'fmt ':
            fmt = struct.unpack('<HHIIHH', body[:16])
        elif cid == b'data':
            data = d[pos + 8:] if size in (0, 0xffffffff) or pos + 8 + size > len(d) else body
            break
        pos += 8 + size + (size & 1)
    tag, ch, rate, _, _, bits = fmt
    assert bits == 32, bits
    a = np.frombuffer(data[:len(data) // (4 * ch) * 4 * ch], dtype='<f4').reshape(-1, ch)
    return rate, a

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    edges = '--edges' in sys.argv
    rate, a = read_wav(args[0])
    names = args[1].split(',') if len(args) > 1 else [str(i) for i in range(a.shape[1])]
    active = np.where(np.abs(a).max(axis=1) > 1e-4)[0]
    if len(active) < rate // 20:
        print('SILENT (%d active frames of %d)' % (len(active), len(a)))
        return
    lo, hi = active[0], active[-1] + 1
    mid = a[lo + (hi - lo) // 4: hi - (hi - lo) // 4] if '--whole' not in sys.argv else a[lo:hi]
    rms = np.sqrt((mid.astype(np.float64) ** 2).mean(axis=0))
    out = []
    for n, r in zip(names, rms):
        if r > 10 ** (-90 / 20):
            out.append('%s=%.2f' % (n, 20 * np.log10(r)))
    total = 10 * np.log10((rms ** 2).sum())
    print(' '.join(out), '| sum=%.2f dBFS active=%.0f ms' % (total, (hi - lo) * 1000.0 / rate))
    if edges:
        seg = a[lo:hi].astype(np.float64)
        step = np.abs(np.diff(seg, axis=0)).max(axis=0)
        print('max step per channel:', ' '.join('%s=%.4f' % (n, s) for n, s in zip(names, step) if s > 1e-5))

main()
