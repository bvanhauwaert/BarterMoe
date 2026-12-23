#!/bin/bash
# An artificial player for testing. It registers, builds a factory, and every so
# often offers some of what it holds, produced or bought, for another good.
# It plays through the
# same web API as anyone else, so the server must already be running.
#
# Usage: tools/bot.sh [forestry|farm|quarry|goldmine|oremine|claypit|ranch] [name]
# Environment:
#   BARTERMOE_PORT   the server's port (default 3000)
#   BOT_DELAY        longest pause between offers, in seconds (default 15)

kinds=(forestry farm quarry goldmine oremine claypit ranch)
goods=(wood grain gold bread stone planks ore steel clay bricks tools cows meat)

kind=${1:-${kinds[RANDOM % ${#kinds[@]}]}}
name=${2:-bot_$kind}
base=http://127.0.0.1:${BARTERMOE_PORT:-3000}
delay=${BOT_DELAY:-15}

# The bot's token is kept, so that it is the same player next time.
mkdir -p data
jar=data/$name.cookie

get() { curl -s -b "$jar" -c "$jar" "$base$1"; }
post() {
    curl -s -b "$jar" -c "$jar" -H 'Content-Type: application/json' -d "$2" "$base$1"
}

me=$(get /api/me) || { echo "no server at $base" >&2; exit 1; }
if [[ $me == *'"user":null'* ]]; then
    me=$(post /api/register "{\"username\":\"$name\"}")
    [[ $me == *'"error"'* ]] && { echo "cannot register $name: $me" >&2; exit 1; }
    echo "$name: registered"
fi
if [[ $me == *'"factories":[]'* ]]; then
    me=$(post /api/factories "{\"kind\":\"$kind\"}")
    [[ $me == *'"error"'* ]] && { echo "cannot build $kind: $me" >&2; exit 1; }
    echo "$name: built a $kind"
fi
echo "$name: trading. Press Ctrl+C to stop."
while sleep $((1 + RANDOM % delay)); do
    me=$(get /api/me) || { echo "$name: server gone" >&2; exit 1; }

    # Everything it holds, whether produced or bought, as "good amount" pairs.
    # Upgrade costs look alike, so only look from the inventory on.
    mapfile -t held < <(grep -o '"amount":"[1-9][0-9]*","good":"[a-z]*"' \
        <<<"${me#*\"inventory\":}" | sed 's/"amount":"\([0-9]*\)","good":"\([a-z]*\)"/\2 \1/')
    ((${#held[@]})) || continue
    read -r sell stock <<<"${held[RANDOM % ${#held[@]}]}"

    # Sell up to 50, or less if it has less. Longer numbers are certainly more.
    most=50
    ((${#stock} < 3 && stock < most)) && most=$stock
    give=$((1 + RANDOM % most))
    # Ask between half and double as much in return.
    want=$((give * (50 + RANDOM % 151) / 100))
    ((want > 0)) || want=1
    others=()
    for good in "${goods[@]}"; do
        [[ $good != "$sell" ]] && others+=("$good")
    done
    buy=${others[RANDOM % ${#others[@]}]}

    offer="{\"giveGood\":\"$sell\",\"give\":\"$give\",\"wantGood\":\"$buy\",\"want\":\"$want\"}"
    result=$(post /api/offers "$offer")
    if [[ $result == *'Cancel an offer'* ]]; then
        # At the limit: withdraw the oldest, which also returns its goods.
        oldest=$(get /api/market | grep -o '"id":[0-9]*' | head -n 1 | cut -d : -f 2)
        post /api/offers/cancel "{\"id\":$oldest}" >/dev/null
        result=$(post /api/offers "$offer")
    fi
    if [[ $result == *'"error"'* ]]; then
        echo "$name: $result"
    elif [[ $result == *'"traded"'* ]]; then
        echo "$name: offered $give $sell for $want $buy, and traded at once"
    else
        echo "$name: offered $give $sell for $want $buy"
    fi
done
