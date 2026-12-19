# Security

The dashboard can read and write game memory and call functions, so the server is locked down:

- **Local only.** Binds to `127.0.0.1`. Nothing on your network can reach it.
- **Per-run key.** A random 128-bit key from `BCryptGenRandom` is made each time the server starts. Every page and WebSocket request needs it. If no secure random source is available, the server does not start.
- **Host and Origin checks.** Requests must use `127.0.0.1` or `localhost` as Host. WebSocket upgrades from a browser must come from the dashboard's own origin. This blocks DNS rebinding and other sites in your browser.
- **GET only** for HTTP. Other methods get 405.
- **Limits.** Header reads time out after 10 seconds. WebSocket frames over 1 MB close the connection. At most 16 connections at once.
- **Content Security Policy** on the page: scripts only from the page itself, sockets only to localhost.
- **Crash safety.** Memory reads and writes check page access first. Calls and writes run under exception guards, so a bad address returns an error and the game keeps running. A bad request never takes down the server thread.
- **Input checks.** Feature definitions, pins and settings are validated. Unknown sections, bad patch bytes and non-numeric values are rejected.
- **Auto stop.** The server stops when the game exits or crashes, and after 10 minutes with no activity.

Known limits:

- The key is written to `loathe.log` so you can open the dashboard by hand. Anyone who can read your game folder can read it while the game runs.
- Any program already running as you on the same PC could read the log or game memory anyway. The key protects against websites and other users, not against local malware.

Found a problem? Open an issue on GitHub. For something serious, contact the author privately first.
