#!/usr/bin/env python3
"""Makes X51/Files/System/TimeZones from this Mac's copy of the time zone database, which is in the public domain:
a line for each place, with the rule its clocks follow from now on, as POSIX writes them."""
import pathlib
zones = pathlib.Path('/usr/share/zoneinfo')
names = {line.split('\t')[2].strip() for line in (zones / 'zone.tab').read_text().splitlines() if not line.startswith('#')} | {'UTC'}
target = pathlib.Path(__file__).parent.parent / 'Files/System/TimeZones'
target.write_text(''.join(f"{name} {(zones / name).read_bytes().rstrip().split(b'\n')[-1].decode()}\n" for name in sorted(names)))
print(f"{len(names)} zones, version {(zones / '+VERSION').read_text().strip()}")
