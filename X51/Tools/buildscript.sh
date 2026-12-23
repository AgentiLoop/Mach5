#!/bin/sh
# Makes Web/PageScript.h of Web/Page.js: the same text as a C string.
printf '// Made of Page.js by Tools/buildscript.sh, which the Makefile runs. Do not change it here.\nstatic const char pageScript[] =\n' > "$2"
sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/??/?\\?/g' -e 's/^/    "/' -e 's/$/\\n"/' "$1" >> "$2"
printf ';\n' >> "$2"
