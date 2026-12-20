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
A factory makes 2 per second at level 1, and each level half as much again,
rounded down to whole goods per second.
A bakery turns every two grain into one bread, and makes less or nothing when
there is not enough grain. A bakery comes with no grain: buy some, or farm it first and then switch.

Closing a factory frees its land and returns nothing else.

A sawmill works like the bakery, turning two wood into one plank, and a smelter
makes one steel out of two ore and three wood.

Upgrading consumes goods, the same amount of each: 100 at first, times the
factory's hardness for every level after that. Gold is never needed.

| Factory | Upgrade takes | Hardness |
| --- | --- | --- |
| Forestry | grain, stone | 2 |
| Farm | wood, stone | 2 |
| Quarry | wood, grain | 2 |
| Bakery | planks, stone | 2 |
| Sawmill | stone, bread | 2 |
| Gold mine | planks, stone | 50 |
| Ore mine | planks, stone, steel | 3 |
| Smelter | planks, stone | 4 |

## Artificial players

With the server running, in another terminal:

```sh
make bot                 # builds a random factory
make bot KIND=goldmine   # or forestry, farm, quarry, oremine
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
| `BARTERMOE_BACKUP_DIR` | `backups` next to the database | Where backups go |
| `BARTERMOE_BACKUP_TICKS` | `5000` | Ticks between backups, `0` for none |

Before going public: put a reverse proxy with HTTPS in front, and rate-limit
`/api/register` there.

## Backups

The running server copies its database every 5000 ticks, about 83 minutes, and
keeps the newest 24 copies, named by their time in UTC. The count starts over
when the server restarts. A copy on the same disk does not survive losing the
disk, so copy them elsewhere too.

To restore one, stop the server, copy it over the database file, delete the
`-wal` and `-shm` files next to that, and start the server again.

## Accounts

A player picks a name and gets a random token in a cookie. There are no
passwords, so an account is lost if the browser's cookies are cleared.
