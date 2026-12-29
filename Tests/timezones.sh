#!/bin/zsh
# X51's rules for time zones against the Mac's: every zone, at every hour of three years and at each day until 2037.
set -euo pipefail
cd ${0:A:h:h}
work=$(mktemp -d)
trap 'rm -rf $work' EXIT
cp Tests/timezones.h $work/X51.h
clang -std=gnu11 -O2 -w -c -o $work/zone.o -IX51/Shared -IX51/Strata/include -I$work X51/Library/TimeZone.c
clang -std=gnu11 -O2 -Wall -Wextra -o $work/zones Tests/timezones.c $work/zone.o
$work/zones X51/Files/System/TimeZones
