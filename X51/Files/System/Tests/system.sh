#!/bin/sh
# Checks X51 from the inside: the shell, processes, files, attributes and layers.
passed=0
failed=0
check() {   # name, wanted, found
    if [ "$2" = "$3" ]; then
        passed=$((passed + 1))
    else
        failed=$((failed + 1))
        echo "FAILED: $1: wanted [$2], found [$3]"
    fi
}
trimmed() { read words; echo $words; }
cut_first() { read first rest; echo $first; }
work=/Temporary/test
rm -rf $work
mkdir -p $work/a/b
cd $work

# The shell
check "quoting" 'a  b $x' "$(echo 'a  b' \$x)"
check "nested quotes" "one two" "$(echo "$(echo "one two")")"
check "pipes" "3" "$(echo one two three | cat | wc -w | trimmed)"
check "variables" "one-two" "$(x=one; y=two; echo ${x}-$y)"
check "defaults" "none" "${missing:-none}"
check "arithmetic" "14 1 -3" "$((2 + 3 * 4)) $((7 % 2 == 1 && 3 < 4)) $((-(1 + 2)))"
check "and, or" "yes" "$(false && echo no || echo yes)"
check "status" "3" "$(sh -c 'exit 3'; echo $?)"
check "for" "a.b.c." "$(for x in a b c; do echo -n $x.; done)"
check "case" "fruit" "$(case apple in [xyz]*) echo no;; a*|b*) echo fruit;; esac)"
check "while" "0 1 2" "$(n=0; echo $(while [ $n -lt 3 ]; do echo $n; n=$((n + 1)); done))"
check "break" "0 1" "$(echo $(for n in 0 1 2 3; do if [ $n = 2 ]; then break; fi; echo $n; done))"
check "function" "2 y" "$(f() { echo $# $2; }; f x y)"
check "subshell" "$work" "$( (cd /; true); pwd)"
check "background" "done" "$( (sleep 0.05; echo -n do) & wait; echo ne)"
check "killed" "137" "$(sh -c 'kill -9 $$'; echo $?)"
check "missing command" "127" "$(nothing_like_this 2> /dev/null; echo $?)"
touch one.txt two.txt three.c
check "names" "one.txt two.txt" "$(echo *.txt)"
check "names in directories" "../test/one.txt" "$(echo ../te*/one*)"
check "no match" "*.none" "$(echo *.none)"
check "errors redirected" "ls: gone: No such file or directory" "$(ls gone 2>&1)"
check "sorting" "1 2 10" "$(echo $(for n in 10 2 1; do echo $n; done | sort -n))"
check "patterns" "abbc" "$(for w in ac abbc abd; do echo $w; done | grep '^ab*[bc]$' | tail -n 1)"

# Files
echo hello > a/file
echo there >> a/file
check "append" "hello there" "$(echo $(cat a/file))"
ln a/file a/b/other
rm a/file
check "a second name" "hello there" "$(echo $(cat a/b/other))"
mv a/b/other a/file
ln -s ../a/file a/link
check "symbolic link" "hello" "$(head -n 1 a/link)"
echo new > new
mv new one.txt
check "rename over" "new" "$(cat one.txt)"
check "directory not empty" "a: Directory not empty" "$(rmdir a 2>&1)"
check "into itself" "a: Invalid argument" "$(mv a a/b 2>&1)"
check "getcwd" "$work/a/b" "$(cd a/b; pwd)"
check "open but nameless" "kept" "$(echo kept > gone; (rm gone; cat) < gone)"
seq 1 60000 > big
check "large file" "60000" "$(wc -l < big | trimmed)"
cp big copy
check "large copy" "" "$(cmp big copy)"
check "large file's end" "60000" "$(tail -n 1 copy)"
for n in $(seq 1 200); do echo $n > a/b/f$n; done
check "many files" "200" "$(ls a/b | grep -c f)"
rm a/b/f1?? a/b/f?
check "fewer files" "91" "$(ls a/b | grep -c f)"

# Attributes
attr a/file colour green
attr a/file size large
attr a/file colour blue
check "attributes" "blue large" "$(attr a/file colour) $(attr a/file size)"
cp a/file a/copied
check "attributes copied" "large" "$(attr a/copied size)"
attr -d a/file size
check "attribute removed" "1" "$(attr a/file | grep -c :)"

# Layers
layer keep testing
echo changed > a/file
rm -r a/b
check "layer keeps contents" "hello" "$(head -n 1 /Layers/testing$work/a/file)"
check "layer keeps names" "91" "$(ls /Layers/testing$work/a/b | grep -c f)"
check "layer keeps attributes" "blue" "$(attr /Layers/testing$work/a/file colour)"
check "layer path" "/Layers/testing/Temporary" "$(cd /Layers/testing/Temporary; pwd)"
check "live tree moves on" "changed" "$(cat a/file)"
check "layer is read-only" "mkdir failed" "$(mkdir /Layers/testing/new 2> /dev/null || echo mkdir failed)"
layer drop testing
check "layer dropped" "0" "$(ls /Layers | grep -c testing)"

# Older versions
rm -rf /Home/versiontest
mkdir /Home/versiontest
cd /Home/versiontest
echo first > note
echo second > note
echo third > other
mv other note
check "versions kept" "first second" "$(echo $(cat /Versions/Home/versiontest/note/*))"
check "versions listed" "2" "$(versions note | wc -l | trimmed)"
check "version shown" "first" "$(versions show note 2)"
rm note
check "version of a removed file" "third" "$(versions show note)"
versions back note 3 > /dev/null
check "version brought back" "first" "$(cat note)"
echo fourth > note
versions back note > /dev/null
check "undone by the next" "first fourth" "$(cat note) $(versions show note)"
check "versions stay as they are" "refused refused refused" "$(cd /Versions/Home/versiontest/note; for file in *; do break; done
    (echo x > "$file") 2> /dev/null || echo -n refused; mv "$file" x 2> /dev/null || echo -n ' refused'; touch new 2> /dev/null || echo ' refused')"
mkdir sub
echo one > sub/deep
echo two > sub/deep
mv sub moved
check "versions go along" "one" "$(versions show moved/deep)"
rm -r moved
check "a folder that is gone" "two" "$(versions show moved/deep)"
versions back moved/deep > /dev/null
check "folder made again" "two" "$(cat moved/deep)"
echo hidden > .hidden
echo again > .hidden
check "hidden files have none" "1" "$(versions show .hidden 2> /dev/null; echo $?)"
check "versions in the folder" "note" "$(versions . | grep note | cut_first)"
versions forget note
check "versions forgotten" "1" "$(versions show note 2> /dev/null; echo $?)"
cd /
rm -r /Home/versiontest /Versions/Home/versiontest

# Archives
mkdir -p zips/in/deep zips/out && cd zips
seq 5000 > in/numbers
echo short > in/deep/short
touch in/empty
ln -s deep/short in/link
chmod 750 in/deep/short
zip -q made.zip in
check "archive is right" "6 of 6 are right" "$(unzip -t made.zip)"
unzip -q -d out made.zip
check "taken out again" "same short short" "$(cmp in/numbers out/in/numbers && echo same) $(cat out/in/deep/short) $(cat out/in/link)"
check "permissions and links kept" "$(ls -l in/deep; ls -l in | grep link)" "$(ls -l out/in/deep; ls -l out/in | grep link)"
check "it is smaller" "yes" "$([ $(wc -c < made.zip | trimmed) -lt 14000 ] && echo yes)"
echo mine > out/in/deep/short
unzip -q -d out made.zip in/deep 2> /dev/null
check "nothing is written over" "1 mine" "$? $(cat out/in/deep/short)"
unzip -q -o -d out made.zip in/deep
check "unless it is said" "0 short" "$? $(cat out/in/deep/short)"
echo longer now > in/deep/short
zip -q made.zip in/deep/short
check "a file replaced in it" "6 of 6 are right, longer now" "$(unzip -t made.zip), $(rm -r out; unzip -q -d out made.zip; cat out/in/deep/short)"
check "beside it under a free name" "./in 2.zip ./in 3.zip ./in 2" "$(touch in.zip; echo $(zip -b in; zip -b in; unzip -b 'in 2.zip'))"
cp in/numbers wrong.zip
check "no archive" "unzip: wrong.zip: it is no zip archive" "$(unzip wrong.zip 2>&1)"
check "a folder and its own archive" "5 in all" "$(cd in; zip -q self.zip .; zip -q self.zip .; unzip -l self.zip | tail -n 1 | (read size packed rest; echo $rest); rm self.zip)"
check "nothing left over" "" "$(ls -a | grep unfinished)"
cd ..

rm -rf $work
check "volume sound" "0 damaged blocks, 0 wrong name counts, 0 bad directory entries" "$(verify | tail -n 1)"
echo "$passed passed, $failed failed"
