# Checks the shell against what POSIX promises. Uses no other programs.
fails=0 count=0
is() { # is NAME WANT GOT
    count=$((count + 1))
    [ "$2" = "$3" ] && return
    fails=$((fails + 1))
    echo "FAILED: $1: want <$2>, got <$3>"
}
nl='
'
# words and quotes
is quotes 'a  b$x"c' 'a  b$x"c'
is double 'a "b" $x `c`' "a \"b\" \$x \`c\`"
is mixed 'ab c' a'b 'c
x='one  two'
is unquoted 'one two' "$(echo $x)"
is quoted 'one  two' "$(echo "$x")"
set -- $x; is split 2 $#
set -- "$x" ''; is empties 2 $#
e=; set -- $e; is vanish 0 $#
set -- a "b c" d
args() { echo $#; }
is at 3 "$(args "$@")"; is star 1 "$(args "$*")"; is star2 'a b c d' "$*"; is at2 4 "$(args $@)"
is inat 3 "$(args "x$@y")"
set --; is noargs 0 "$(args "$@")"
IFS=:; p=a:b::c; set -- $p; is ifs 4 $#; is ifs3 '' "$3"; set -- a b; is joined a:b "$*"; unset IFS
is ansi "a${nl}b" $'a\nb'
is comment a "$(echo a # b
)"
# parameters
unset u; v=hello.tar.gz
is dash d "${u-d}"; is colon d "${e:-d}"; is nocolon '' "${e-d}"; is plus y "${v:+y}"; is plus2 '' "${u+y}"
: ${n:=new}; is assign new "$n"
is length 12 ${#v}; is short hello.tar "${v%.*}"; is long hello "${v%%.*}"; is front tar.gz "${v#*.}"; is front2 gz "${v##*.}"
is slice ell "${v:1:3}"; is slice2 gz "${v: -2}"; is sub hexxo.tar.gz "${v//l/x}"; is sub1 hexlo.tar.gz "${v/l/x}"; is upper HELLO.TAR.GZ "${v^^}"
is nested 'a b' "${u:-"a b"}"; is nested2 deep "${u:-${u:-deep}}"; is quotedpat 'a*b' "${u-a*b}"
q='*'; is star3 '*' "$q"; w='a*b'; is litpat b "${w#a"*"}"
is error 1 "$(sh -c ': ${zz:?gone}; echo no' 2>/dev/null; echo $?)"
# arithmetic
i=5
is math 17 $((i + 4 * 3)); is paren 27 $(((i + 4) * 3)); is neg -2 $((-5 / 2)); is mod -1 $((-5 % 2))
is tern 1 $((i > 3 ? 1 : 2)); is logic 1 $((i == 5 && !0)); is bits 14 $((6 ^ 8)); is shift 40 $((i << 3)); is hex 255 $((0xff))
is power 1024 $((2 ** 10)); is binary 10 $((2#1010)); is sets 8 $((i += 3)); is after 8 $i; is inc 8 $((i++)); is inc2 9 $i; is cmp 1 $((3 <= 3))
is nestedm 6 $(( $(echo 2) * 3 ))
# control flow
r=; for k in 1 2 3 4 5; do [ $k = 2 ] && continue; [ $k = 5 ] && break; r=$r$k; done; is for 134 $r
r=; i=0; while [ $i -lt 3 ]; do i=$((i+1)); r=$r$i; done; is while 123 $r
r=; i=0; until [ $i -ge 3 ]; do i=$((i+1)); done; is until 3 $i
r=; for a in 1 2; do for b in 1 2; do [ $b = 2 ] && continue 2; r=$r$a$b; done; done; is continue2 1121 $r
f() { case $1 in a|b) echo ab;; [0-9]*) echo num;; "*") echo star;; '') echo none;; *) echo other;; esac; }
is case1 ab "$(f b)"; is case2 num "$(f 42x)"; is case3 star "$(f '*')"; is case4 none "$(f '')"; is case5 other "$(f xyz)"
if false; then r=1; elif true; then r=2; else r=3; fi; is elif 2 $r
is andor yes "$(false && echo no || echo yes)"; ! true; is not 1 $?
fact() { [ $1 -le 1 ] && { echo 1; return; }; echo $(($1 * $(fact $(($1 - 1))))); }; is recursion 720 "$(fact 6)"
g() { local v=inner; v2=set; return 7; }; v=outer; g; is status 7 $?; is local outer $v; is global set $v2
is subshell 1 "$(x=1; (x=2); echo $x)"
is group 12 "$({ echo -n 1; echo -n 2; })"
is stay 'x y' "$(echo $(echo 'echo y' | sh -c 'echo x'; echo y))"
is posparam 'b 2' "$(h() { shift; echo $1 $#; }; h a b c)"
is ten j "$(h() { echo ${10}; }; h a b c d e f g h i j)"
# substitution, pipes and redirection
is backtick 'x y' "`echo x \`echo y\``"
is parens ')' "$(case a in a) echo ')';; esac)"
is trailing "a${nl}${nl}b" "$(printf 'a\n\nb\n\n\n')"
is pipe 'got a b' "$(echo a b | { read x y; echo got $x $y; })"
is pipestat 3 "$(true | (exit 3); echo $?)"
t=/tmp/sht$$
echo one > $t; echo two >> $t; { read a; read b; } < $t; is files onetwo $a$b
{ echo out; echo bad >&2; } > $t 2>&1; r=; while read l; do r="$r$l."; done < $t; is both out.bad. $r
{ echo x; echo y >&2; } &> $t; r=; while read l; do r=$r$l; done < $t; is all xy $r
read a b << END
$v and $((1 + 1))
END
is here 'outer and 2' "$a $b"
read a <<'END'
$v
END
is herelit '$v' "$a"
r=$(while read l; do echo "[$l]"; done <<-END
	tabbed
	END
); is heretab '[tabbed]' "$r"
read a <<< "a string"; is herestr 'a string' "$a"
exec 3> $t; echo three >&3; exec 3>&-; read a < $t; is fd3 three $a
is noclobber '' "$(echo a > $t)"
is readsplit 'a|b c' "$(echo '  a   b c ' | { read x y; echo "$x|$y"; })"
is readraw 'a\b' "$(echo 'a\b' | { read -r x; echo "$x"; })"; is readcook ab "$(echo 'a\b' | { read x; echo "$x"; })"
is lastline 'x1' "$(printf x | { read a; echo $a$?; })"
# globs and braces
d=/tmp/shd$$; mkdir $d 2>/dev/null || command mkdir $d; cd $d; : > b.c; : > a.c; : > 'x y'; : > .hid; : > a1
is glob 'a.c b.c' "$(echo *.c)"; is globq '*.c' "$(echo '*.c')"; is none '*.zip' "$(echo *.zip)"; is range 'a.c b.c' "$(echo [ab].*)"; is globnot 'x y' "$(echo [!ab]*)"
is path "$d/a.c" "$(echo $d/a.*)"; for z in x*; do is space 'x y' "$z"; done
cd - > /dev/null
is brace 'a1 a2 b1 b2' "$(echo {a,b}{1,2})"; is seq '1 2 3' "$(echo {1..3})"; is letters 'c b a' "$(echo {c..a})"; is nobrace '{a} {}' "$(echo {a} {})"
is tilde "$HOME/x" ~/x; is notilde '~' '~'
# the rest
is eval 3 "$(eval 'x=3; echo $x')"
is trapexit 'a bye' "$(sh -c 'trap "echo bye" EXIT; echo -n "a "')"
is trapsig caught "$(sh -c 'trap "echo caught" TERM; kill -TERM $$')"
is errexit 1 "$(sh -ec 'false; echo no'; echo $?)"; is errok yes "$(sh -ec 'false || true; if false; then :; fi; echo yes')"
is nounset 1 "$(sh -uc 'echo $nope' 2>/dev/null; echo $?)"
is scoped '1 ' "$(z() { echo $zz; }; zz=1 z; echo $zz | { read a; echo -n; }) "
is env val "$(vv=val sh -c 'echo $vv')"; is noexport '' "$(ww=1; sh -c 'echo $ww')"; export ww=2; is export 2 "$(sh -c 'echo $ww')"
is notfound 127 "$(nosuchthing 2>/dev/null; echo $?)"; is syntax 2 "$(sh -c 'if; then' 2>/dev/null; echo $?)"
is cargs 'n a b' "$(sh -c 'echo $0 $@' n a b)"
is printf '007|ab  |1.50|A' "$(printf '%03d|%-4s|%.2f|\101' 7 ab 1.5)"; is printfs 'a b ' "$(printf '%s ' a b)"
is testops ok "$([ a != b -a ! -e /nope -a -d /tmp -a 3 -gt 2 ] && echo ok)"
is getopts 'a:- b:val left:x' "$(set -- -a -bval x; while getopts ab: o; do echo -n "$o:${OPTARG:--} "; done; shift $((OPTIND-1)); echo left:$1)"
sleepy() { return 4; }; sleepy & wait $!; is wait 4 $?
is pipefail 1 "$(set -o pipefail; false | true; echo $?)"
alias say='echo said'
is alias 'said hi' "$(say hi)"
is long 5000 "$(i=0; s=; while [ $i -lt 500 ]; do s=${s}0123456789; i=$((i+1)); done; echo ${#s})"
a=1 b=$a; is order 1 $b; x+=z; is append 'one  twoz' "$x"
is continued ab a\
b
[ $fails = 0 ] && echo "ok $count"
