"""Export the original music at 11025 Hz for the DOS runtime."""
import struct
from concurrent.futures import ThreadPoolExecutor

import export_snd

RATE = 11025


def fnv1a(s):
    h = 0x811C9DC5
    for b in s.encode('utf-8'):
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h or 1


def write_music11(d, music, path, cache):
    with ThreadPoolExecutor(max_workers=export_snd.AUDIO_WORKERS) as executor:
        encoded = executor.map(lambda src: export_snd.ffmpeg_adpcm(src, RATE, cache),
                               music.values())
        res = dict(zip(music, encoded))
    n = len(d.sounds)
    table = [(0, 0, 0, 0)] * n
    pos = 8 + 4 + 16 * n
    with open(path, 'wb') as f:
        f.write(b'UTMUS11\0' + struct.pack('<I', n) + b'\0' * (16 * n))
        for i in sorted(res):
            blob = res[i]
            ns = struct.unpack_from('<I', blob, 0)[0]
            data = blob[4:]
            f.write(data)
            table[i] = (pos, len(data), ns, fnv1a(d.sounds[i].name))
            pos += len(data)
        f.seek(12)
        for t in table:
            f.write(struct.pack('<4I', *t))
    print('%s: %d streams, %d KB' % (path, len(res), pos // 1024))

