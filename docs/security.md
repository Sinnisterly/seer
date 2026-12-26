# Security

The dashboard can read and write game memory and call functions, so the server is locked down:

- **Local only.** Binds to `127.0.0.1`. Nothing on your network can reach it.
- **Per-run key.** A random 128-bit key from `BCryptGenRandom` is made each time the server starts. Every page and WebSocket request needs it. If no secure random source is available, the server does not start.
- **Host and Origin checks.** Requests must use `127.0.0.1` or `localhost` as Host. WebSocket upgrades from a browser must come from the dashboard's own origin. This blocks DNS rebinding and other sites in your browser.
- **GET only** for HTTP. Other methods get 405.
- **Limits.** A connection has 10 seconds in total to send its headers. WebSocket frames over 1 MB close the connection. A request nested more than 256 levels deep gets an error and the connection stays open. At most 16 connections at once. When all are taken, the oldest one without the key is dropped to make room, so other programs cannot lock you out.
- **Content Security Policy** on the page: only the page's own scripts run, listed by hash, so injected ones do not. Sockets only to localhost.
- **Slow clients.** Messages to a dashboard are queued and sent on their own thread, so a tab that stops reading does not stall the game. While it is behind, it keeps the last 2000 log lines and the newest of each other update. It is dropped only after it takes nothing for five minutes.
- **Crash safety.** Memory reads and writes check page access first. Calls and writes run under exception guards, so a bad address returns an error and the game keeps running. A bad request never takes down the server thread.
- **Input checks.** Feature definitions, pins and settings are validated. Unknown sections, bad patch bytes and non-numeric values are rejected.
- **Auto stop.** The server stops when the game exits or crashes, and after 10 minutes with no activity. Changing watch values count as activity only while a dashboard is connected.

Known limits:

- Seer warns when it sees the files of a well-known anti-cheat next to a game. It only checks the file names. It does not block, hide from or change an anti-cheat, and it cannot see every one.
- Dashboard links contain a session key. Use the dashboard hotkey and keep links, screenshots and browser history private. Older logs may contain keys. Stop the game before sharing diagnostics and redact private details.
- Local software with access to the game process may read the key.

Found a security problem? Report it privately, as [SECURITY.md](../SECURITY.md) describes. Open an issue for anything else.
