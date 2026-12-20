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

## Artificial players

With the server running, in another terminal:

```sh
make bot                 # builds a random factory
make bot KIND=goldmine   # or forestry, farm
```

It offers some of its goods for others every few seconds until you press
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
