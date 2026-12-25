#!/bin/zsh
# What Chrome on this Mac says about a page for the web tests: Tests/chrome.sh Tests/Web/blocks.html. No line may begin with DIFF.
perl -e 'alarm 40; exec @ARGV' "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --headless=new --user-data-dir=${TMPDIR:-/tmp}/mach5-chrome --no-first-run --enable-logging=stderr --use-angle=metal --timeout=6000 --dump-dom "file://${1:A}" 2>&1 | grep -a 'CONSOLE' | sed 's/.*CONSOLE:[0-9]*\] //; s/, source: .*//' | cut -c1-300
