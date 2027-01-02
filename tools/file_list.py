#!/usr/bin/env python3
"""tools/file_list.py <list.txt>...: writes host/game_files.h, the names of the files every one of those lists has
(one list a release: a line a file, its path from the Media folder, a tab, its size), for host/file_check.cpp."""
import sys
from pathlib import Path

discs = []
for name in sys.argv[1:]:
    raw = Path(name).read_bytes()
    disc = {}
    for line in raw.decode('utf-16' if raw[:2] in (b'\xff\xfe', b'\xfe\xff') else 'utf-8-sig').splitlines():
        part = line.split('\t')
        if len(part) >= 2 and part[1].isdigit() and int(part[1]):   # an empty one says nothing
            disc[part[0].lower()] = part[0]
    discs.append(disc)
if not discs:
    sys.exit(__doc__)
common = [discs[0][k] for k in sorted(set.intersection(*map(set, discs)))]
folders = {}
for path in common:
    folder, _, file = path.rpartition('\\')
    if ' ' in file or '"' in file:
        sys.exit(f'{path}: a space or a quote in its name')
    folders.setdefault(folder.lower(), (folder, []))[1].append(file)

out = ['/* Made by tools/file_list.py: the files in Media that every release has. Names only. */',
       f'enum {{ GAME_FILES = {len(common)} }};',
       'static const struct { const char *folder, *files; } kGameFiles[] = {']
for folder, files in folders.values():
    out.append('\t{ "%s",' % folder.replace('\\', '\\\\'))
    line = ''
    for file in files:
        if len(line) + len(file) > 108:
            out.append(f'\t  "{line}"')
            line = ''
        line += file + ' '
    out.append(f'\t  "{line}" }},')
out.append('};')
Path(__file__).parent.parent.joinpath('host', 'game_files.h').write_text('\n'.join(out) + '\n')
print(len(common), 'files in', len(folders), 'folders')
