#!/usr/bin/env python3
# same_audio.py A.wav B.wav: are two float32 captures sample-identical once all-zero frames are removed?
# (Silence before/after, and the gaps an underrun on a loaded host inserts, are all-zero frames.)
import sys, struct
import numpy as np
sys.path.insert(0, __import__('os').path.dirname(__file__))

def read(path):
    d = open(path, 'rb').read()
    pos = 12
    while pos + 8 <= len(d):
        cid, size = d[pos:pos + 4], struct.unpack('<I', d[pos + 4:pos + 8])[0]
        if cid == b'fmt ':
            ch = struct.unpack('<H', d[pos + 10:pos + 12])[0]
        elif cid == b'data':
            body = d[pos + 8:]
            a = np.frombuffer(body[:len(body) // (4 * ch) * 4 * ch], dtype='<f4').reshape(-1, ch)
            nz = np.where(np.abs(a).max(axis=1) > 0)[0]
            return a[nz], (int(nz[-1] - nz[0] + 1 - len(nz)) if len(nz) else 0)
        pos += 8 + size + (size & 1)

(a, ga), (b, gb) = read(sys.argv[1]), read(sys.argv[2])
if a.shape == b.shape and a.tobytes() == b.tobytes():
    print('IDENTICAL: %d frames x %d channels, bit for bit (zero frames inside: %d / %d)' % (a.shape + (ga, gb)))
else:
    n = min(len(a), len(b))
    print('DIFFERENT: shapes %s %s, max abs diff over the common part %.3g' % (a.shape, b.shape, np.abs(a[:n] - b[:n]).max() if n else -1))
    sys.exit(1)
