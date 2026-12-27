# The C compiler: the language, itself, and its messages.
cd /tmp || exit 1
fail() { echo "FAIL $*"; exit 1; }
n=0
ok() { n=$((n + 1)); }
expect() { [ "$2" = "$3" ] || fail "$1: expected <$2>, got <$3>"; ok; }

cc -w -o lang /usr/share/tests/lang.c || fail "lang.c does not compile"
./lang > out || fail "lang: $(cat out)"
ok

# The compiler compiles itself, twice. Both results have to be the same.
cc -o cc1 /usr/src/cc/*.c || fail "cc does not compile itself"
./cc1 -o cc2 /usr/src/cc/*.c || fail "the compiled cc does not work"
cmp cc1 cc2 || fail "cc1 and cc2 differ"
./cc2 -w -run /usr/share/tests/lang.c > out || fail "lang with cc2: $(cat out)"
ok

run() { echo "$1" > t.c; cc -run t.c 2>&1; }
expect hello "hello, world" "$(run '#include <stdio.h>
int main() { puts("hello, world"); return 0; }')"
echo 'int main(int n, char **v) { return n * 10 + v[1][0]; }' > t.c
cc -run t.c 0 x; expect status 78 $?
echo 'int twice(int x) { return 2 * x; } int shared;' > a.c
echo 'int twice(int); extern int shared; static int own; int main(void) { shared = 4; return twice(shared) + own; }' > b.c
cc -c a.c && cc -c b.c && cc -o ab a.o b.o; ./ab; expect objects 8 $?
cc -o ab a.c b.c; ./ab; expect "two files" 8 $?
echo 'int main(void) { return V; }' > t.c; cc -DV=9 -run t.c; expect -D 9 $?

says() { # the message, then the program
    out=$(run "$2") && fail "accepted: $2"
    case $out in *"$1"*) ok ;; *) fail "expected <$1> for <$2>, got <$out>" ;; esac
}
says 't.c:1:27: error: expected ";"' 'int main(void) { return 1 }'
says '"y" has not been declared' 'int main(void) { return y; }'
says 'has no member "z"' 'struct s { int x; } v; int main(void) { return v.z; }'
says 'needs more arguments' 'int f(int, int); int main(void) { return f(1); }'
says 'too many arguments' 'int f(int); int main(void) { return f(1, 2); }'
says 'not defined anywhere' 'int f(void); int main(void) { return f(); }'
says 'there is no function "main"' 'int f(void) { return 1; }'
says 'cannot be assigned to' 'int main(void) { 3 = 4; return 0; }'
says '"x" is const' 'int main(void) { const int x = 1; x = 2; return 0; }'
says 'there is no label "out"' 'int main(void) { goto out; }'
says 'there is another case 1' 'int main(void) { switch (1) { case 1: case 1: ; } return 0; }'
says 'is defined twice' 'int f(void) { return 1; } int f(void) { return 2; }'
says 'no #endif' '#if 1
int main(void) { return 0; }'
says 'no file "nope.h"' '#include "nope.h"'
says 'never closed' 'int main(void) { if (1) {'
says '"long long"' 'long long x; int main(void) { return 0; }'
says 'cannot be used on' 'struct s { int x; } a, b; int main(void) { return a + b; }'
expect "several errors" 3 "$(run 'int main(void) { a = 1; b = 2; return c; }' | grep -c error:)"
rm -f lang cc1 cc2 out t.c a.c b.c a.o b.o ab
echo "ok $n"
