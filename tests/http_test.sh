#!/bin/sh
# Starts the server on a throwaway database and checks the account endpoints.
# Usage (from the project root): sh tests/http_test.sh build/bartermoe
server=$1
port=3999
base=http://127.0.0.1:$port
tmp=$(mktemp -d)
failures=0

BARTERMOE_DB="$tmp/test.db" BARTERMOE_PORT=$port BARTERMOE_BACKUP_TICKS=1 "$server" >"$tmp/server.log" 2>&1 &
pid=$!
trap 'kill $pid 2>/dev/null; rm -rf "$tmp"' EXIT

curl -s --retry 20 --retry-delay 1 --retry-connrefused -o /dev/null "$base/"

# expect <status> <description> <curl arguments...>
expect() {
    want=$1 what=$2
    shift 2
    got=$(curl -s -o "$tmp/body" -w '%{http_code}' "$@")
    if [ "$got" != "$want" ]; then
        echo "FAIL $what: expected $want, got $got"
        failures=1
    fi
}
body_has() {
    if ! grep -q -- "$1" "$tmp/body"; then
        echo "FAIL body lacks $1: $(cat "$tmp/body")"
        failures=1
    fi
}
# upgrade <status> <description> <curl arguments...>
upgrade() {
    want=$1 what=$2
    shift 2
    got=$(curl -s -i -m 2 "$@" -H 'Connection: Upgrade' -H 'Upgrade: websocket' \
        -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' \
        "$base/ws" | head -n 1 | cut -d ' ' -f 2)
    if [ "$got" != "$want" ]; then
        echo "FAIL $what: expected $want, got $got"
        failures=1
    fi
}

json='Content-Type: application/json'
name='{"username":"tester"}'
jar="$tmp/cookies"

expect 200 "front page" "$base/"
expect 404 "unknown path" "$base/nope"
expect 200 "not registered" "$base/api/me"
body_has '"user":null'
upgrade 401 "socket without token"
upgrade 401 "socket with made-up token" -b 'token=abc'

expect 415 "form post" -d 'username=tester' "$base/api/register"
expect 400 "bad JSON" -H "$json" -d '{' "$base/api/register"
expect 400 "wrong type" -H "$json" -d '{"username":1}' "$base/api/register"
expect 400 "bad name" -H "$json" -d '{"username":"a b"}' "$base/api/register"
expect 413 "huge body" -H "$json" -d "$(printf '%05000d' 0)" "$base/api/register"

expect 200 "register" -c "$jar" -H "$json" -d "$name" "$base/api/register"
body_has '"amount":"0","good":"wood"'
body_has '"amount":"0","good":"grain"'
body_has '"land":10000'
body_has '"factories":\[\]'
body_has '"freeLand":10000'
expect 409 "name taken" -H "$json" -d "$name" "$base/api/register"
expect 200 "returning player" -b "$jar" "$base/api/me"
body_has '"name":"tester"'
upgrade 101 "socket with token" -b "$jar"

build() {
    want=$1 what=$2 kind=$3
    shift 3
    expect "$want" "$what" -H "$json" -d "{\"kind\":\"$kind\"}" "$@" "$base/api/factories"
}
build 401 "build without account" farm
build 400 "build unknown factory" castle -b "$jar"
expect 415 "build by form post" -b "$jar" -d 'kind=farm' "$base/api/factories"
build 200 "build a forestry" forestry -b "$jar"
body_has '"canUpgrade":false,"cost":\[{"amount":"100","good":"grain"},{"amount":"100","good":"stone"}\]'
body_has '"level":1,"name":"Forestry","produces":"wood","rate":"2"'
body_has '"freeLand":0'
build 409 "build without free land" farm -b "$jar"
expect 409 "upgrade too early" -b "$jar" -H "$json" -d '{"id":1}' "$base/api/factories/upgrade"
expect 404 "upgrade no factory" -b "$jar" -H "$json" -d '{"id":99}' "$base/api/factories/upgrade"
expect 401 "upgrade without account" -H "$json" -d '{"id":1}' "$base/api/factories/upgrade"
expect 401 "close without account" -H "$json" -d '{"id":1}' "$base/api/factories/close"
expect 404 "close no factory" -b "$jar" -H "$json" -d '{"id":99}' "$base/api/factories/close"

# Backups go next to the database, and one is taken every tick here.
sleep 2
ls "$tmp"/backups/bartermoe-*.db >/dev/null 2>&1 || { echo "FAIL no backup taken"; failures=1; }

# The game loop pushes new amounts over the socket, and they keep growing.
curl -s -m 3 -b "$jar" -H 'Connection: Upgrade' -H 'Upgrade: websocket' \
    -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' \
    -o "$tmp/body" "$base/ws"
pushed=$(grep -a -o '"type":"state"' "$tmp/body" | wc -l)
if [ "$pushed" -lt 3 ]; then
    echo "FAIL game loop: expected at least 3 updates, got $pushed"
    failures=1
fi
grep -a -q '"name":"tester"' "$tmp/body" && grep -a -q '"market":[1-9]' "$tmp/body" ||
    { echo "FAIL update lacks the name or market number"; failures=1; }
grep -a -q '"auction":{' "$tmp/body" || { echo "FAIL update lacks the auction"; failures=1; }
# A player with no connection is simulated too.
expect 200 "register a second player" -c "$tmp/away" -H "$json" -d '{"username":"away"}' "$base/api/register"
build 200 "build a farm" farm -b "$tmp/away"
sleep 3
expect 200 "away player" -b "$tmp/away" "$base/api/me"
body_has '"amount":"[1-9][0-9]*","good":"grain"'

expect 200 "production" -b "$jar" "$base/api/me"
body_has '"amount":"[1-9][0-9]*","good":"wood"'
body_has '"amount":"0","good":"grain"'
# Barter: the forester sells wood, the farmer pays in grain.
expect 200 "market script" "$base/market.js"
trade() {
    want=$1 what=$2 path=$3 data=$4
    shift 4
    expect "$want" "$what" -H "$json" -d "$data" "$@" "$base/api/$path"
}
offer='{"giveGood":"wood","give":"2","wantGood":"grain","want":"1"}'
expect 401 "market without account" "$base/api/market?sell=wood&buy=grain"
trade 401 "offer without account" offers "$offer"
trade 400 "offer of nothing" offers '{"giveGood":"wood","give":"0","wantGood":"grain","want":"1"}' -b "$jar"
trade 400 "offer for the same good" offers '{"giveGood":"wood","give":"1","wantGood":"wood","want":"1"}' -b "$jar"
trade 409 "offer of too much" offers '{"giveGood":"wood","give":"999999","wantGood":"grain","want":"1"}' -b "$jar"
trade 200 "post offer" offers "$offer" -b "$jar"
expect 200 "market for the buyer" -b "$tmp/away" "$base/api/market?sell=grain&buy=wood"
body_has '"accept":\[{"give":"2","giveGood":"wood","id":1,"mine":false,"seller":"tester"'
trade 409 "accept own offer" offers/accept '{"id":1}' -b "$jar"
trade 404 "cancel another's offer" offers/cancel '{"id":1}' -b "$tmp/away"
trade 200 "accept offer" offers/accept '{"id":1}' -b "$tmp/away"
trade 404 "accept it twice" offers/accept '{"id":1}' -b "$tmp/away"
expect 200 "seller was paid" -b "$jar" "$base/api/me"
body_has '"amount":"1","good":"grain"'
trade 200 "post another" offers "$offer" -b "$jar"
trade 200 "cancel it" offers/cancel '{"id":2}' -b "$jar"
# A matching offer trades by itself: the farmer takes the forester's 2 for 1.
trade 200 "post to be matched" offers "$offer" -b "$jar"
trade 200 "matching offer" offers '{"giveGood":"grain","give":"1","wantGood":"wood","want":"2"}' -b "$tmp/away"
body_has '"traded":{"paid":"1","received":"2"}'
expect 200 "nothing left on the market" -b "$jar" "$base/api/market?sell=wood&buy=grain"
body_has '"mine":\[\]'

expect 200 "close a factory" -b "$jar" -H "$json" -d '{"id":1}' "$base/api/factories/close"
body_has '"factories":\[\]'
body_has '"freeLand":10000'
build 200 "build another on the freed land" farm -b "$jar"
expect 200 "second registration keeps the account" -b "$jar" -H "$json" \
    -d '{"username":"other"}' "$base/api/register"
body_has '"name":"tester"'

# The land auction: nobody here owns gold, so a good bid is refused for that.
expect 200 "auction script" "$base/auction.js"
trade 401 "bid without account" bids '{"amount":"5"}'
trade 400 "bid of nothing" bids '{"amount":"0"}' -b "$jar"
trade 409 "bid below the minimum" bids '{"amount":"99"}' -b "$jar"
body_has 'at least 100'
trade 409 "bid without gold" bids '{"amount":"500"}' -b "$jar"
body_has 'much gold'

trade 401 "warehouse without account" warehouses '{}'
trade 409 "warehouse without land or gold" warehouses '{}' -b "$jar"
trade 404 "close no warehouse" warehouses/close '{}' -b "$jar"

expect 200 "chat script" "$base/chat.js"
trade 401 "chat without account" chat '{"text":"hi"}'
trade 400 "say nothing" chat '{"text":"   "}' -b "$jar"
trade 400 "say too much" chat "{\"text\":\"$(printf '%0141d' 0)\"}" -b "$jar"
trade 200 "say something" chat '{"text":"hi"}' -b "$jar"
trade 429 "say it too soon" chat '{"text":"hi"}' -b "$jar"

kill -0 $pid 2>/dev/null || { echo "FAIL server died"; failures=1; }
if [ $failures -eq 0 ]; then
    echo "HTTP tests passed"
else
    cat "$tmp/server.log"
fi
exit $failures
