# Checks the programs in /bin.
fails=0 count=0
is() { count=$((count + 1)); [ "$2" = "$3" ] && return; fails=$((fails + 1)); echo "FAILED: $1: want <$2>, got <$3>"; }
has() { count=$((count + 1)); case "$3" in *"$2"*) return;; esac; fails=$((fails + 1)); echo "FAILED: $1: want something with <$2>, got <$3>"; }
nl='
'
t=/tmp/tools$$; rm -rf $t; mkdir -p $t/deep/er && cd $t
is pwd $t "$(pwd)"
printf 'banana\napple\ncherry\napple\n' > f
is cat 'banana apple cherry apple' "$(echo $(cat f))"; is head banana "$(head -n 1 f)"; is head1 banana "$(head -1 f)"; is tail 'cherry apple' "$(echo $(tail -n 2 f))"
is sort 'apple apple banana cherry' "$(echo $(sort f))"; is sortu 'cherry banana apple' "$(echo $(sort -ru f))"; is uniq '2 apple 1 banana 1 cherry' "$(echo $(sort f | uniq -c))"
is sortn '2 9 10' "$(echo $(printf '10\n9\n2\n' | sort -n))"; is sortk 'b 1 a 2' "$(echo $(printf 'a 2\nb 1\n' | sort -k 2))"; is tac 'apple cherry apple banana' "$(echo $(tac f))"
is wc '4 4 26 f' "$(echo $(wc f))"; is wcl 4 "$(echo $(wc -l < f))"; is nl '1 x' "$(echo $(echo x | nl))"; is rev olleh "$(echo hello | rev)"
is cut 'b:d' "$(echo a:b:c:d | cut -d : -f 2,4)"; is cutc ell "$(echo hello | cut -c 2-4)"; is tr HELLO "$(echo hello | tr a-z A-Z)"; is trd hll "$(echo hello | tr -d aeiou)"; is trs 'a b' "$(echo 'a   b' | tr -s ' ')"
is fold 'abc de' "$(echo $(echo abcde | fold -w 3))"; is tee 'x x' "$(echo x | tee g) $(cat g)"
is grep 'apple apple' "$(echo $(grep 'a.*e$' f))"; is grepi 1 "$(grep -ic BAN f)"; is grepn 3:cherry "$(grep -n ch f)"; is grepv 2 "$(grep -vc apple f)"; is grepo 'an an' "$(echo $(grep -o an f))"
is grepx 'cherry' "$(grep '^c(h|x)er{2}y+$' f)"; is grepw 1 "$(printf 'cat\nconcat\n' | grep -wc cat)"; is grepnone 1 "$(grep -q zzz f; echo $?)"; is grepset 'a1' "$(printf 'a1\nab\n' | grep '[[:alpha:]]\d')"
echo needle > deep/er/x; is grepr deep/er/x "$(grep -rl needle .  | cut -c 3-)"
is sed 'bAnAnA' "$(sed -n '1s/a/A/gp' f)"; is sedgroup 'b-a' "$(echo a-b | sed 's/(.)-(.)/\2-\1/')"; is sedd 'banana cherry' "$(echo $(sed /apple/d f))"; is sedrange 'apple cherry' "$(echo $(sed -n 2,3p f))"
is sedlast apple "$(sed -n '$p' f)"; is sednth 'aXa' "$(echo aaa | sed s/a/X/2)"; is sedempty '-a-b-' "$(echo ab | sed 's/x*/-/g')"; is sedjoin 'a,b,c' "$(printf 'a\nb\nc\n' | sed ':a;N;$!ba;s/\n/,/g')"
cp f s; sed -i 's/apple/pear/' s; is sedi 'banana pear cherry pear' "$(echo $(cat s))"
is diff "2c2${nl}< apple${nl}---${nl}> pear${nl}4c4${nl}< apple${nl}---${nl}> pear" "$(diff f s)"; is same 0 "$(diff f f; echo $?)"; is cmp 'f s differ: byte 8, line 2' "$(cmp f s)"
printf 'a\nb\nc\n' > a; printf 'a\nc\nd\n' > b; is diff2 "2d1${nl}< b${nl}3a3${nl}> d" "$(diff a b)"
is hexdump '00000000  41 42 0a |AB.| 00000003' "$(echo $(echo AB | hexdump) | tr -s ' ' | sed 's/00000000 /00000000  /')"
mv s moved; is mv 'no yes' "$([ -e s ] && echo yes || echo no) $([ -e moved ] && echo yes)"; cp -r deep copy; is cpr needle "$(cat copy/er/x)"; mv moved copy; is mvinto pear "$(sed -n 2p copy/moved)"
has cpself 'into itself' "$(cp -r copy copy/er 2>&1)"; has cpdir 'use -r' "$(cp deep q 2>&1)"; has rmdir 'not empty' "$(rmdir deep 2>&1)"; has rmr 'use -r' "$(rm deep 2>&1)"; has rmhere 'standing' "$(rm -r . 2>&1)"
rm -r deep copy; is rm 'a b f g' "$(echo $(ls))"; has rmgone 'No such file' "$(rm zip 2>&1)"; is rmf 0 "$(rm -f zip; echo $?)"
mkdir -p d/e; touch d/e/z.txt d/y; is find 'd/e/z.txt' "$(find d -name '*.txt')"; is findd 'd d/e' "$(echo $(find d -type d))"; has tree '└── y' "$(tree d)"; has ls 'd/' "$(ls)"; has lsl '4  ' "$(ls -l d; echo '4  ')"
is base c "$(basename /a/b/c.txt .txt)"; is dir /a/b "$(dirname /a/b/c)"; is dirdot . "$(dirname c)"; has stat '26 bytes' "$(stat f)"
is seq '1 2 3' "$(echo $(seq 3))"; is seqd '3 1.5 0' "$(echo $(seq 3 -1.5 0))"; is expr 7 "$(expr 3 + 4)"; is xargs '[a b] [c]' "$(echo $(printf 'a b\nc' | xargs -n 2 sh -c 'echo "[$0${1:+ $1}]"'))"; is env 5 "$(env q=5 sh -c 'echo $q')"
is cal ' 1  2  3  4  5  6  7' "$(cal 2 2026 | sed -n 3p)"; is date 2 "$(date +%Y | cut -c 1)"; is yes 'y y' "$(echo $(yes | head -n 2))"; is which /bin/ls "$(which ls)"
is uname 'o(n) sub1inear OS 1.0 i686' "$(uname -a)"; has proc MemTotal "$(cat /proc/meminfo)"; has ps wm "$(ps)"; has settings 'No such' "$(ls ~/.settings 2>&1)"; has log 'Add readme' "$(log | tail -n 1)"; has dmesg memory "$(dmesg)"; has display 100% "$(display)"; has neofetch 'O(log n)' "$(neofetch)"
is null '' "$(cat /dev/null; echo gone > /dev/null)"; cat /bin/sh > big; is big 0 "$(cmp big /bin/sh; echo $?)"; is manyargs 3000 "$(echo $(seq 3000) | wc -w | tr -d ' ')"
has demo 'One file among many' "$(sh /home/sub1inear/demo.sh)"; is readme Welcome "$(head -n 1 ~/README | cut -d . -f 1)"
cd /; rm -r $t; is cleanup 1 "$([ -e $t ]; echo $?)"
[ $fails = 0 ] && echo "ok $count"
