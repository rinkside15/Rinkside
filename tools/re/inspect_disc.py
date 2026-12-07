"""Read-only XDVDFS inventory and XEX metadata; writes reproducible JSON evidence.

Bounds, directory cycles, duplicate paths, missing volumes/XEX, and truncated reads
must fail rather than silently emit a partial inventory. No game code is executed.
"""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct


def inspect(iso):
    size = iso.stat().st_size
    with iso.open('rb') as stream:
        def read(offset, length):
            if offset < 0 or length < 0 or offset + length > size:
                raise ValueError('Read outside image')
            stream.seek(offset)
            data = stream.read(length)
            if len(data) != length:
                raise ValueError('Truncated image')
            return data

        for base in (0, 0xfb20, 0x20600, 0x2080000, 0xfd90000, 0x18300000):
            if base + 65564 <= size:
                header = read(base + 65536, 28)
                if header[:20] == b'MICROSOFT*XBOX*MEDIA':
                    break
        else:
            raise ValueError('No supported XDVDFS volume')
        root_sector, root_size = struct.unpack_from('<II', header, 20)
        files, directories, seen_tables, paths = [], [], set(), set()

        def walk(sector, length, prefix='', depth=0):
            if depth > 256 or not 14 <= length <= 32 << 20:
                raise ValueError('Invalid directory size/depth')
            offset = base + sector * 2048
            if offset in seen_tables:
                raise ValueError('Repeated directory table')
            seen_tables.add(offset)
            table = read(offset, length)
            pending, seen = [0], set()
            while pending:
                ordinal = pending.pop()
                p = ordinal * 4
                if ordinal in seen or p + 14 > length:
                    raise ValueError('Directory cycle or invalid node')
                seen.add(ordinal)
                left, right, sec, count, attr, n = struct.unpack_from('<HHIIBB', table, p)
                if not n or p + 14 + n > length:
                    raise ValueError('Invalid name')
                name = table[p+14:p+14+n].decode('ascii')
                if name in ('.', '..') or '/' in name or '\\' in name:
                    raise ValueError('Invalid path component')
                path = prefix + name
                if path.casefold() in paths:
                    raise ValueError('Duplicate path')
                paths.add(path.casefold())
                at = base + sec * 2048
                if at + count > size:
                    raise ValueError('Entry outside image')
                item = {'path': path, 'offset': at, 'size': count}
                if attr & 0x10:
                    directories.append(item)
                    if count:
                        walk(sec, count, path + '/', depth + 1)
                else:
                    files.append(item)
                pending.extend(x for x in (left, right) if x)

        walk(root_sector, root_size)
        files.sort(key=lambda x: x['path'].casefold())
        xex = next(x for x in files if x['path'].lower() == 'default.xex')
        data = read(xex['offset'], xex['size'])
        if data[:4] != b'XEX2' or len(data) < 24:
            raise ValueError('Missing XEX2 header')
        flags, pe_offset, _, security_offset, optional_count = struct.unpack_from('>5I', data, 4)
        if 24 + optional_count * 8 > len(data):
            raise ValueError('Truncated XEX optional headers')
        optional = dict(struct.unpack_from('>II', data, 24 + i * 8) for i in range(optional_count))
        metadata = {'module_flags': hex(flags), 'pe_data_offset': hex(pe_offset),
                    'security_offset': hex(security_offset),
                    'optional_headers': {hex(k): hex(v) for k, v in optional.items()}}
        if 0x40006 in optional:
            at = optional[0x40006]
            if at + 24 > len(data):
                raise ValueError('Truncated execution ID')
            media, version, base_version, title, platform, executable, disc, discs, save = struct.unpack_from('>4I4BI', data, at)
            metadata['execution_id'] = dict(media_id=f'{media:08X}', version=f'{version:08X}',
                base_version=f'{base_version:08X}', title_id=f'{title:08X}', platform=platform,
                executable_type=executable, disc_number=disc, disc_count=discs, savegame_id=f'{save:08X}')
        xex = dict(xex, sha256=hashlib.sha256(data).hexdigest(), metadata=metadata)
        digest = hashlib.sha256()
        stream.seek(0)
        while block := stream.read(8 << 20):
            digest.update(block)
    if iso.stat().st_size != size:
        raise ValueError('Image changed during inspection')
    return dict(iso_name=iso.name, iso_size=size, iso_sha256=digest.hexdigest(),
        game_partition_offset=base, volume_descriptor_offset=base+65536,
        root_sector=root_sector, root_size=root_size, file_count=len(files),
        file_bytes=sum(x['size'] for x in files), directory_count=len(directories),
        extensions=dict(Counter(Path(x['path']).suffix.lower() or '<none>' for x in files).most_common()),
        default_xex=xex, directories=sorted(directories, key=lambda x:x['path'].casefold()), files=files,
        limitations=['File payloads other than default.xex are inventoried, not individually hashed or decoded.',
                    'No disc authentication, executable signature verification, decryption, or execution.'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('iso', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    report = inspect(args.iso)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({k:v for k,v in report.items() if k not in ('files', 'directories')}, indent=2))
