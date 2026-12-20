# BarterMoe

An incremental web game: produce one good, barter with other players for the rest.

- `server/` C++20 game server (uWebSockets)
- `web/` plain HTML and JavaScript, no build step

## Build (Linux or WSL)

```sh
sudo apt install build-essential git nlohmann-json3-dev
make deps
make run
```

Then open http://localhost:3000.
