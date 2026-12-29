<p align="center">
  <img src="assets/hero.svg" alt="ChotoLink — Long link? Make it choto." width="100%">
</p>

<p align="center">
  <strong>A high-performance URL shortener written in C++.</strong><br>
  Paste a long URL, get a short link. No account — clicks counted, people not tracked.
</p>

<p align="center">
  <img src="https://img.shields.io/badge/C%2B%2B-20-FF5C33" alt="C++20">
  <img src="https://img.shields.io/badge/framework-Crow-171310" alt="Crow framework">
  <img src="https://img.shields.io/badge/database-SQLite-171310" alt="SQLite">
  <img src="https://img.shields.io/badge/license-MIT-171310" alt="MIT license">
  <img src="https://img.shields.io/badge/status-in%20development-C93A17" alt="Status: in development">
</p>

> [!NOTE]
> **Status: in development.** The full v1 feature set works locally —
> shortening, custom aliases, expiry, cached redirects, click stats,
> delete, and rate limiting — but there is no live demo yet;
> `choto.vabobd.top` is the planned domain, and deployment plus measured
> benchmarks are the final phase. The full v1 is specified in
> [REQUIREMENT.md](REQUIREMENT.md).

## Features

- **Shorten and redirect** — 6-character codes, served from an in-memory
  cache so the redirect path stays fast.
- **Custom alias** — `choto.vabobd.top/niuna` instead of a random code.
  Aliases are case-insensitive; generated codes keep their exact case.
- **Expiry dates** — a link can stop working on a date you choose
  (expired links answer `410 Gone`; their stats stay readable).
- **Click stats** — total clicks, last-clicked time, and a 7-day chart
  (Asia/Dhaka days), including clicks not yet flushed to disk.
- **Click counting** — atomic counters in memory, flushed to SQLite in a
  batch every 5 seconds. Counts only: no IP addresses, user agents, or
  referrers are stored.
- **No account needed** — creating a link returns a delete token; only its
  SHA-256 hash is stored. Delete sends the token in an `X-Delete-Token`
  header. Your links and tokens live in your browser's localStorage.
- **Rate limiting** — per IP: 10 link creations/minute, 60 stats+delete
  requests/minute, with `Retry-After` on `429`. Redirects are unlimited.
- **URL validation** — `http`/`https` only, no embedded credentials, no
  redirect loops back to ChotoLink itself.

## Design preview

The approved homepage design (Concept A "Chain-C"). This is a design mock,
not a running app, and the click numbers in it are illustrative.

<p align="center">
  <img src="assets/homepage-preview.png" alt="ChotoLink homepage design preview" width="100%">
</p>

Brand assets live in [`assets/`](assets/): the animated
[hero banner](assets/hero.svg), the [logo](assets/logo.svg), and the
[app icon](assets/icon.svg). The full identity board is in
[Figma](https://www.figma.com/design/BLZqHF2nK8ZxvelkEhJsjm).

## How it works

One C++ binary serves everything — the page, the API, and the redirects —
backed by a single SQLite file. No separate frontend deploy, no database
server.

```mermaid
flowchart LR
    B["Browser"] -->|"GET / · POST /api/links"| S["C++20 server (Crow)"]
    V["Visitor"] -->|"GET /{code}"| S
    S --> C["In-memory cache<br/>code → long URL"]
    S --> D[("SQLite<br/>one file, WAL mode")]
    C -.->|"cache miss"| D
    S -.->|"click counts flushed<br/>in batches every 5s"| D
```

- **Redirects** are answered from the in-memory cache; SQLite is only read
  on a cache miss.
- **Clicks** are counted with atomic counters in memory and flushed to
  SQLite in a batch every 5 seconds (and on graceful shutdown). A crash can
  lose a few seconds of click counts; the links themselves are written
  immediately and are never lost this way.
- **Frontend** is plain HTML/CSS/JavaScript embedded in the binary — no
  build step, no framework, no CDN.
- Benchmarks will be measured and published here at launch. No numbers
  until they are real.

## API

The full v1 API is implemented. Full specification in
[REQUIREMENT.md](REQUIREMENT.md#5-http-api). Errors use one shape:
`{ "error": { "code": "...", "message": "..." } }`.

| Method & path | Purpose |
|---------------|---------|
| `GET /` | Home page |
| `GET /healthz` | Health check |
| `POST /api/links` | Create a short link (optional `alias`, `expires_at`) |
| `GET /{code}` | Redirect to the original URL (302; 410 when expired) |
| `GET /api/links/{code}/stats` | Total clicks and last 7 days |
| `DELETE /api/links/{code}` | Delete a link (`X-Delete-Token` header) |

```http
POST /api/links
Content-Type: application/json

{ "url": "https://example.com/a/very/long/path", "alias": "niuna" }
```

The `201` response carries `code`, `short_url`, `created_at`,
`expires_at`, and a `delete_token` shown once — keep it to delete the
link later:

```http
DELETE /api/links/niuna
X-Delete-Token: <token from the create response>
```

## Tech stack

| Layer | Choice | Why |
|-------|--------|-----|
| Backend | C++20 + [Crow](https://github.com/CrowCpp/Crow) | Small, multithreaded, readable code |
| Database | SQLite (WAL) | One file, no server, trivial backup |
| Frontend | Plain HTML/CSS/JS | One page, one action; served by the C++ binary |
| Build & ship | CMake, Docker, GitHub Actions | One-command run, CI on every PR |
| Hosting (planned) | Home server + Cloudflare Tunnel | `choto.vabobd.top`, near-zero RAM |

## Roadmap

- [x] Product discussion and [REQUIREMENT.md](REQUIREMENT.md)
- [x] Brand and UI design (Figma, Concept A "Chain-C")
- [x] **Phase 1 — Foundation:** CMake, Crow server, `/healthz`, embedded
      page, Docker, CI
- [x] **Phase 2 — Core:** SQLite schema, create link, cached redirect,
      batched click counting
- [ ] **Phase 3 — Polish:** custom alias, expiry, stats, delete token,
      rate limiting, browser history, tests
- [ ] **Phase 4 — Launch:** measured benchmarks, deploy to
      `choto.vabobd.top`, portfolio listing

## Privacy

Clicks are counted, people are not tracked. ChotoLink stores no IP
addresses, user agents, or referrers for clicks — only daily counts per
link. Your created links and their delete tokens stay in your own browser.

## Development

[REQUIREMENT.md](REQUIREMENT.md) is the source of truth: locked decisions,
the API specification, and the phase plan.

### Run with Docker (one command)

```bash
docker compose up --build
```

Then open <http://localhost:8080>. The health check lives at
<http://localhost:8080/healthz>.

### Build from source

You need a C++20 compiler, CMake 3.24+, Git, and OpenSSL development
headers (`libssl-dev` on Debian/Ubuntu). Crow, Asio, SQLite (the pinned
official amalgamation, compiled in), and Catch2 are fetched and pinned by
CMake.

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
./build/chotolink            # serves on http://localhost:8080
```

Configuration is environment variables only: `PORT` (default `8080`),
`THREADS` (default: hardware concurrency), `BASE_URL` (default
`http://localhost:8080`, used to build `short_url` values), `DB_PATH`
(default `./chotolink.db`), `CREATE_RATE_LIMIT` (default `10` creations
per IP per minute), `STATS_RATE_LIMIT` (default `60` stats+delete
requests per IP per minute), and `TRUST_PROXY` (default off; set it only
behind a trusted proxy such as Cloudflare Tunnel, so the rate limiter
reads the real client IP from `CF-Connecting-IP` / `X-Forwarded-For`
instead of the proxy's address). See REQUIREMENT.md section 11.

## License

[MIT](LICENSE) © Mohammad Sijan

## Author

Built by **Mohammad Sijan** — [sijan.pro.bd](https://sijan.pro.bd) ·
[GitHub](https://github.com/Seizmann)

লম্বা link, ছোট করে ফেলো।
