#!/bin/sh
# Starts the server on a throwaway database and checks the account endpoints.
# Usage (from the project root): sh tests/http_test.sh build/bartermoe
server=$1
port=3999
base=http://127.0.0.1:$port
tmp=$(mktemp -d)
failures=0

BARTERMOE_DB="$tmp/test.db" BARTERMOE_PORT=$port "$server" >"$tmp/server.log" 2>&1 &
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
expect 413 "huge body" -H "$json" -d "$(printf '%02000d' 0)" "$base/api/register"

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
body_has '"factories":\[{"name":"Forestry","produces":"wood"}\]'
body_has '"freeLand":0'
build 409 "build without free land" farm -b "$jar"

# The game loop pushes new amounts over the socket, and they keep growing.
curl -s -m 3 -b "$jar" -H 'Connection: Upgrade' -H 'Upgrade: websocket' \
    -H 'Sec-WebSocket-Version: 13' -H 'Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==' \
    -o "$tmp/body" "$base/ws"
pushed=$(grep -a -o '"type":"state"' "$tmp/body" | wc -l)
if [ "$pushed" -lt 3 ]; then
    echo "FAIL game loop: expected at least 3 updates, got $pushed"
    failures=1
fi
# A player with no connection is simulated too.
expect 200 "register a second player" -c "$tmp/away" -H "$json" -d '{"username":"away"}' "$base/api/register"
build 200 "build a farm" farm -b "$tmp/away"
sleep 3
expect 200 "away player" -b "$tmp/away" "$base/api/me"
body_has '"amount":"[1-9][0-9]*","good":"grain"'

expect 200 "production" -b "$jar" "$base/api/me"
body_has '"amount":"[1-9][0-9]*","good":"wood"'
body_has '"amount":"0","good":"grain"'
expect 200 "second registration keeps the account" -b "$jar" -H "$json" \
    -d '{"username":"other"}' "$base/api/register"
body_has '"name":"tester"'

kill -0 $pid 2>/dev/null || { echo "FAIL server died"; failures=1; }
if [ $failures -eq 0 ]; then
    echo "HTTP tests passed"
else
    cat "$tmp/server.log"
fi
exit $failures
