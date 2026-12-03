"""Sound export: embedded effects -> SFX.DAT (8-bit signed PCM mono),
external music -> MUSIC.DAT (IMA ADPCM mono blocks, 1024 bytes / 2041 samples)."""
import os
import struct
import subprocess
import hashlib
from concurrent.futures import ThreadPoolExecutor

KIND_NONE, KIND_SFX, KIND_STREAM = 0, 1, 2
BLOCK = 1024
BLOCK_SAMPLES = 2041
AUDIO_WORKERS = 2


def ffmpeg_pcm(src_bytes_or_path, rate):
    args = ['ffmpeg', '-v', 'error', '-i', 'pipe:0' if isinstance(src_bytes_or_path, bytes) else src_bytes_or_path,
            '-ac', '1', '-ar', str(rate), '-f', 's8', '-acodec', 'pcm_s8', 'pipe:1']
    p = subprocess.run(args, input=src_bytes_or_path if isinstance(src_bytes_or_path, bytes) else None,
                       capture_output=True, check=True)
    return p.stdout


def ffmpeg_adpcm(path, rate, cache_dir):
    st = os.stat(path)
    key = hashlib.md5(('%s|%d|%d|%d' % (os.path.basename(path), st.st_size, int(st.st_mtime), rate)).encode()).hexdigest()
    cp = os.path.join(cache_dir, key + '.adp')
    if os.path.exists(cp):
        with open(cp, 'rb') as f:
            return f.read()
    tmp = cp + '.wav'
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', path, '-ac', '1', '-ar', str(rate), '-c:a', 'adpcm_ima_wav',
                    '-block_size', str(BLOCK), tmp], check=True)
    a = open(tmp, 'rb').read()
    os.remove(tmp)
    i = 12
    data = None
    nsamples = None
    while i < len(a):
        cid = a[i:i + 4]
        ln = struct.unpack_from('<I', a, i + 4)[0]
        if cid == b'fact':
            nsamples = struct.unpack_from('<I', a, i + 8)[0]
        if cid == b'data':
            data = a[i + 8:i + 8 + ln]
        i += 8 + ln + (ln & 1)
    if nsamples is None:
        nsamples = len(data) // BLOCK * BLOCK_SAMPLES
    blob = struct.pack('<I', nsamples) + data
    with open(cp, 'wb') as f:
        f.write(blob)
    return blob


def music_sources(d, assets_dir):
    files = {f.lower(): f for f in os.listdir(assets_dir)
             if os.path.isfile(os.path.join(assets_dir, f))}
    music = {}
    missing = set()
    for i, s in enumerate(d.sounds):
        if s.flags & 1 and 0 <= s.audio_id < len(d.audio):
            continue
        if s.file and s.file.lower() in files:
            music[i] = os.path.join(assets_dir, files[s.file.lower()])
        elif s.file:
            missing.add(s.file)
    if missing:
        examples = ", ".join(sorted(missing)[:8])
        raise ValueError(f"{len(missing)} music files missing from {assets_dir} (e.g. {examples}). "
                         "Use the complete game installation.")
    return music


def export_sounds(d, jobs_mus, sfx_path, mus_path, cache_dir, sfx_rate=22050, mus_rate=22050, log=print):
    os.makedirs(cache_dir, exist_ok=True)
    meta = [dict(kind=KIND_NONE, offset=0, length=0, rate=0, bits=0, loop_start=0, samples=0)
            for _ in d.sounds]
    jobs_sfx = {i: d.audio[s.audio_id] for i, s in enumerate(d.sounds)
                if s.flags & 1 and 0 <= s.audio_id < len(d.audio)}
    with ThreadPoolExecutor(max_workers=AUDIO_WORKERS) as ex:
        sfx_res = dict(zip(jobs_sfx.keys(), ex.map(lambda b: ffmpeg_pcm(b, sfx_rate), jobs_sfx.values())))
        mus_res = dict(zip(jobs_mus.keys(), ex.map(lambda p: ffmpeg_adpcm(p, mus_rate, cache_dir), jobs_mus.values())))
    pos = 0
    with open(sfx_path, 'wb') as f:
        f.write(b'UTSFX001')
        pos = 8
        for i in sorted(sfx_res):
            pcm = sfx_res[i]
            f.write(pcm)
            meta[i] = dict(kind=KIND_SFX, offset=pos, length=len(pcm), rate=sfx_rate, bits=8, loop_start=0,
                           samples=len(pcm))
            pos += len(pcm)
            pad = (-pos) % 4
            f.write(b'\0' * pad)
            pos += pad
    log('SFX.DAT: %d sounds, %d KB' % (len(sfx_res), pos // 1024))
    with open(mus_path, 'wb') as f:
        f.write(b'UTMUS001')
        pos = 8
        for i in sorted(mus_res):
            blob = mus_res[i]
            ns = struct.unpack_from('<I', blob, 0)[0]
            data = blob[4:]
            f.write(data)
            meta[i] = dict(kind=KIND_STREAM, offset=pos, length=len(data), rate=mus_rate, bits=4, loop_start=0,
                           samples=ns)
            pos += len(data)
    log('MUSIC.DAT: %d streams, %d KB' % (len(mus_res), pos // 1024))
    return meta
