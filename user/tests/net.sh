# Checks the network: to ourselves, and to the router that the test pretends to be.
fails=0 count=0
is() { count=$((count + 1)); [ "$2" = "$3" ] && return; fails=$((fails + 1)); echo "FAILED: $1: want <$2>, got <$3>"; }
has() { count=$((count + 1)); case "$3" in *"$2"*) return;; esac; fails=$((fails + 1)); echo "FAILED: $1: want something with <$2>, got <$3>"; }
t=/tmp/net$$; rm -rf $t; mkdir -p $t/www/sub && cd $t
has address 192.168.86.100 "$(net)"; has gateway 192.168.86.1 "$(net | grep gateway)"
has pingself '2 of 2 came back' "$(ping -c 2 127.0.0.1)"; has pingus '1 of 1' "$(ping -c 1 192.168.86.100)"; has pingrouter '1 of 1' "$(ping -c 1 192.168.86.1)"
is dns 'example.test 10.1.2.3' "$(dns example.test)"; has nohost 'No such host' "$(dns nowhere.test 2>&1)"; is number '1.2.3.4 1.2.3.4' "$(dns 1.2.3.4)"
has refused 'Connection refused' "$(nc localhost 9 2>&1 < /dev/null)"

# Something big in both directions at once.
cat /bin/sh /bin/cc /bin/tools > big; is big yes "$([ $(wc -c < big) -gt 200000 ] && echo yes)"
nc -l 1234 < big > there & sleep 0.3
nc localhost 1234 < big > back; wait
is there 0 "$(cmp big there; echo $?)"; is back 0 "$(cmp big back; echo $?)"

# A web server and its visitors.
echo hello > www/a.txt; echo '<p>sub</p>' > www/sub/index.html; cp big www/big; echo secret > secret
httpd -p 8081 www > log & server=$!; sleep 0.3
u=http://localhost:8081
is get hello "$(wget -O - $u/a.txt)"; is index '<p>sub</p>' "$(wget -O - $u/sub)"; has list 'href="sub/"' "$(wget -O - $u/)"
has missing '404' "$(wget -O - $u/none 2>&1)"; has outside '404' "$(wget -O - $u/../secret 2>&1)"; has outside2 '404' "$(wget -O - $u/%2e%2e/secret 2>&1)"
wget -q $u/big; is download 0 "$(cmp big www/big; echo $?)"
all=; for i in 1 2 3 4 5 6; do wget -q -O p$i $u/big & all="$all $!"; done; wait $all
for i in 1 2 3 4 5 6; do is parallel$i 0 "$(cmp big p$i; echo $?)"; done
has busy 'already in use' "$(httpd -p 8081 2>&1)"; has log '127.0.0.1 200 /a.txt' "$(cat log)"
kill $server; wait 2> /dev/null; has closed refused "$(wget $u/a.txt 2>&1)"

# Through the page.
is web 'page http://example.test/x?y=1' "$(wget -O - 'http://example.test/x?y=1')"; is secure 'page https://example.test/' "$(wget -O - https://example.test)"
has forbidden 'could not be fetched' "$(wget http://forbidden.test/ 2>&1)"; has webmissing 404 "$(wget http://example.test/missing 2>&1)"
wget -q http://example.test/large; is large 300000 "$(wc -c < large | tr -d ' ')"
cd /; rm -r $t
[ $fails = 0 ] && echo "ok $count"
