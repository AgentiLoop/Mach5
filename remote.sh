#!/bin/zsh
# Runs a command on the Raspberry Pi with X51 in this network, as user 0 there, and prints what it says:
#   ./remote.sh 'uname -a; ps'              the command, for sh; this ends with its result
#   ./remote.sh -i 'cat > /Home/a' < a      with input: this brings a file there
#   ./remote.sh 'cat /Home/a' > a           and this one back
#   ./remote.sh 'cat /dev/messages'         what the kernel has said
# -t SECONDS: how long at most (60). -a ADDRESS, -p PORT: where; otherwise the network is searched for it.
# The key is made by ./card.sh, which puts it on the card too. Whoever has it can do anything on that computer.
set -euo pipefail
here=${0:A:h} seconds=60 input=0 address= port=5151
while getopts 't:ia:p:' option; do
    case $option in t) seconds=$OPTARG;; i) input=1;; a) address=$OPTARG;; p) port=$OPTARG;; *) exit 2;; esac
done
shift $((OPTIND - 1))
[[ $# -gt 0 ]] || { sed -n '2,8s/^# \{0,1\}//p' $0 >&2; exit 2; }
folder="$HOME/Library/Application Support/Mach5" tool=$here/X51/Build/remote
mkdir -p $here/X51/Build
if [[ ! -x $tool || $here/X51/Tools/remote.c -nt $tool || $here/X51/Library/Remote.h -nt $tool || $here/X51/Library/Cryptography.c -nt $tool ]]; then
    /usr/bin/clang -O2 -o $tool $here/X51/Tools/remote.c $here/X51/Library/Cryptography.c
fi
answers() { /usr/bin/nc -z -G 1 $1 $port > /dev/null 2>&1; }
if [[ -z $address ]]; then
    [[ ! -f $folder/address ]] || address=$(<$folder/address)
    if [[ -z $address ]] || ! answers $address; then
        own=$(ipconfig getifaddr en0 || ipconfig getifaddr en1)
        address=$(for last in {1..254}; do (answers ${own%.*}.$last && echo ${own%.*}.$last) & done; wait) || true
        address=${address%%$'\n'*}
        [[ -n $address ]] || { echo "remote: no X51 answers in ${own%.*}.*" >&2; exit 125; }
        echo $address > $folder/address
        echo "remote: found at $address" >&2
    fi
fi
exec $tool "$folder/remote.key" $address $port $seconds $input "$*"
