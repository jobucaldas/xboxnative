# steamdl-cli

Linux CLI client for the public Steam CM WebSocket and CDN content protocol, reusing the launcher's pure headers under `src/xbox-test/app/`.

## Build

Requires `libcurl` (with WebSocket support), OpenSSL (`libssl`/`libcrypto`), `zlib`, and `libzstd`.

```sh
bash src/tools/steamdl-cli/build.sh
```

Output defaults to `out/steamdl-cli/steamdl-cli`.

## Subcommands

- `qr-login <state-dir>`: begins QR auth, writes `<state-dir>/qr.png`, polls until approved, and saves `<state-dir>/steam_session.bin` with mode `0600`.
- `list-owned <state-dir>`: logs onto a CM WebSocket with the saved session and prints `appid\tplaytime\tname` lines from `Player.GetOwnedGames#1`.
- `download <state-dir> <appid> <dest-dir>`: downloads and SHA-1 verifies all selected Windows public-branch depots for `<appid>` into `<dest-dir>`. Supports resuming already-valid chunks on disk.
- `app-ticket <state-dir> <appid> <out-file>`: requests `ClientGetAppOwnershipTicket`, validates it with `steam_app_ticket::parse`, and writes the ticket with mode `0600`.

Set `STEAMDL_DRY_RUN=1` with `download` to print selected depots and byte totals without writing files.

Tokens, tickets, and SteamIDs are never printed to stdout or stderr.
