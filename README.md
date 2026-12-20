# BarterMoe

An incremental web game: build factories that produce goods, and barter with other
players.

- `server/` C++20 game server (uWebSockets)
- `web/` plain HTML and JavaScript, no build step

## Build (Linux or WSL)

```sh
sudo apt install build-essential git ca-certificates curl nlohmann-json3-dev libsqlite3-dev libsodium-dev libgmp-dev
make deps
make test
make run
```

Then open http://localhost:3000.

## Factories

Opening a factory shows its level, what it makes and what the next level costs.
Each level makes half as much again, rounded down to whole goods per second.
A bakery turns every two grain into one bread, and makes less or nothing when
there is not enough grain. A bakery comes with no grain: buy some, or farm it first and then switch.

Closing a factory frees its land and returns nothing else.

Upgrading consumes wood, grain and bread, never gold: 100 of each at first, times the
factory's hardness (2, or 50 for the gold mine) for every level after that.

## Artificial players

With the server running, in another terminal:

```sh
make bot                 # builds a random factory
make bot KIND=goldmine   # or forestry, farm
```

It offers some of what it holds, produced or bought, every few seconds until you press
Ctrl+C. Run several at once for a livelier market.

## Settings

Environment variables:

| Name | Default | Meaning |
| --- | --- | --- |
| `BARTERMOE_DB` | `data/bartermoe.db` | SQLite database file |
| `BARTERMOE_PORT` | `3000` | Port on 127.0.0.1 |
| `BARTERMOE_SECURE_COOKIE` | off | Set to `1` when served over HTTPS |

Before going public: put a reverse proxy with HTTPS in front, and rate-limit
`/api/register` there.

## Accounts

A player picks a name and gets a random token in a cookie. There are no
passwords, so an account is lost if the browser's cookies are cleared.
