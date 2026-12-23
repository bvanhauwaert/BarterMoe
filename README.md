# BarterMoe

An incremental web game: build factories that produce goods, and barter with other
players.

- `server/` C++20 game server (uWebSockets)
- `web/` plain HTML and JavaScript, no build step
- `deploy/` nginx and systemd files for a server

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
Factories work every other tick, that is every 2 seconds. A factory then makes 2
at level 1, and each level half as much again,
rounded down to whole goods.
A bakery turns every two grain into one bread, and makes less or nothing when
there is not enough grain. A bakery comes with no grain: buy some, or farm it first and then switch.

A factory can hire a worker, who adds half to what it makes without using more
ingredients. The worker eats half as much food as the factory makes by itself
(1 each time at level 1), and adds nothing while there is not enough. The food is
bread or meat, whichever there is more of, but a bakery's worker only eats meat
and a butcher's only bread.

Closing a factory frees its land and returns nothing else.

A sawmill works like the bakery, turning two wood into one plank, and a smelter
makes one steel out of two ore and three wood. A kiln makes one brick out of two
clay and one wood, and a workshop one set of tools out of one steel and two
planks.

A ranch raises cows, and a butcher turns two cows into one meat.

Upgrading consumes goods, the same amount of each: 100 at first, times the
factory's hardness for every level after that. Gold is never needed. From level 4
on, an upgrade also takes tools or bricks, as much of it as of the others.

| Factory | Upgrade takes | From level 4 also | Hardness |
| --- | --- | --- | --- |
| Forestry | grain, stone | tools | 2 |
| Farm | wood, stone | tools | 2 |
| Quarry | wood, grain | tools | 2 |
| Bakery | planks, stone | bricks | 2 |
| Sawmill | stone, bread | bricks | 2 |
| Gold mine | planks, stone | tools | 50 |
| Ore mine | planks, stone, steel | tools | 3 |
| Smelter | planks, stone | bricks | 4 |
| Clay pit | wood, grain | tools | 2 |
| Kiln | stone, planks | tools | 3 |
| Workshop | planks, steel | bricks | 5 |
| Ranch | wood, grain | tools | 2 |
| Butcher | planks, stone | bricks | 2 |

## Chat

The server keeps the last 10 messages in memory only, so a restart clears them.
A message has at most 140 characters, and a player can send one every 3 seconds.

## Artificial players

With the server running, in another terminal:

```sh
make bot                 # builds a random factory
make bot KIND=goldmine   # or forestry, farm, quarry, oremine, claypit, ranch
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
| `BARTERMOE_AUCTION_TICKS` | `4000` | Length of a land auction round |

Before going public, follow "Deploying" below: HTTPS and rate limits come from
nginx.

## Storage and warehouses

Everything but gold takes storage, goods set aside in barter offers included,
and what does not fit is lost. Everyone can hold 50,000 goods. A warehouse takes
a hectare and adds room: the first 75,000, and each further one twice as much as
the one before. It is paid for in gold, 1,000 for the first and twice as much
each time, which goes to the state.

## Land auction

Every 4000 ticks, about 67 minutes, land is auctioned for gold. Players bid
against those who own as many hectares as they do, and the highest bid in each
group wins one more. All bids can be seen, and outbidding someone at the last
second is allowed. A bid can be raised but not withdrawn, and its gold is set
aside until the round ends.

A bid must be at least 100 gold, and at least what any group with less land bids
in this round, or bid the last time it did. One that ends up lower is not
awarded, and returned.

Winning bids go to the state. Every 10 ticks it pays each player 1 gold, as long
as it has enough to pay all of them.

## Deploying

For a Debian server. Build as above, then:

```sh
sudo apt install nginx certbot python3-certbot-nginx

# The program and the page, in /opt/bartermoe. Build first as yourself, so that
# sudo only copies.
sudo make install

# The service. The database and backups go in /var/lib/bartermoe.
sudo cp deploy/bartermoe.service /etc/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable --now bartermoe

# nginx: edit the domain in the copy first.
sudo cp deploy/nginx.conf /etc/nginx/conf.d/bartermoe.conf
sudo nano /etc/nginx/conf.d/bartermoe.conf
sudo nginx -t && sudo systemctl reload nginx
sudo certbot --nginx -d example.com
```

Point the domain's DNS at the server before running `certbot`. To update, copy
the new `build/bartermoe` and `web/` over and run
`sudo systemctl restart bartermoe`. Nothing is produced while it restarts.

`journalctl -u bartermoe` shows the server's messages. Backups are in
`/var/lib/bartermoe/backups`: copy them off the machine now and then.
To update a running server: `make`, `sudo make install`, then
`sudo systemctl restart bartermoe`.

`deploy/nginx.conf` limits registrations and connections per address. Certbot
edits the copy in `/etc/nginx/conf.d`, so after the first time, change that copy
by hand and do not copy the file over it again.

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
