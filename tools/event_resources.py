"""Read and write compressed EventFlow resources from the local game."""
import os
from pathlib import Path
import struct
import sys
import tempfile

if sys.version_info >= (3, 14):
    from compression import zstd
else:
    from backports import zstd

DICTIONARIES = 'Pack/ZsDic.pack.zs'


def dictionaries(frame):
    data = zstd.decompress(frame)
    header, size, base = struct.unpack_from('<HxxII', data, 4)
    if data[:4] != b'SARC' or size != len(data) or data[header:header+4] != b'SFAT':
        raise ValueError('invalid compression dictionary pack')
    result = {}
    for i in range(struct.unpack_from('<H', data, header+6)[0]):
        lo, hi = struct.unpack_from('<II', data, header+20+i*16)
        d = zstd.ZstdDict(data[base+lo:base+hi])
        result[d.dict_id] = d
    return result


def write_if_changed(path, data):
    if path.is_file() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    name = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
            name = f.name
            f.write(data)
        os.replace(name, path)
    finally:
        if name:
            Path(name).unlink(missing_ok=True)
