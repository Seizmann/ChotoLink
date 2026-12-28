# ChotoLink — Requirement

> A high-performance URL shortener written in C++.
>
> Status: discussion complete (2026-12-28); design approved and build started
> the same day on Sijan's word. Phase 1 (foundation) is the current phase.
>
> Markers used in this document:
> - **DECISION** — locked by Sijan during the discussion.
> - **DEFAULT** — proposed by Sam where the discussion did not settle a detail.
>   Sijan can change any DEFAULT before or during the build.
> - **OPEN** — deliberately left for later.

## 1. Purpose

- **DECISION:** ChotoLink is a basic C++ backend project built to fill the C++
  gap in Sijan's portfolio (sijan.pro.bd). It must be small enough to finish,
  but polished enough not to look like a tutorial exercise: a live demo, a
  public repo, tests, Docker, CI, and measured benchmark numbers.
- The product itself is a public URL shortener with click analytics: paste a
  long URL, get a short link, optionally choose a custom alias and an expiry
  date, and see how many times the link was clicked.

## 2. Locked decisions

| # | Topic | Decision |
|---|-------|----------|
| 1 | Name | **DECISION:** ChotoLink |
| 2 | Backend | **DECISION:** C++20 with the Crow framework (not Drogon, not a raw Boost.Asio server) |
| 3 | Frontend | **DECISION:** Plain HTML/CSS/JavaScript, served by the C++ server itself. No React/Vite, no HTMX, no separate frontend deploy |
| 4 | Database | **DECISION:** SQLite — one file, no database server (not PostgreSQL) |
| 5 | UI language | **DECISION:** English |
| 6 | Accounts | **DECISION:** No account/login in v1 |
| 7 | Deploy | **DECISION:** Sijan's home server, `choto.vabobd.top`, via Cloudflare Tunnel |
| 8 | Repo & license | **DECISION:** Public GitHub repo, MIT license |
| 9 | Process | **DECISION:** Discussion first, this REQUIREMENT.md second, build later. Each phase is approved by Sijan before the next starts |

## 3. Scope (v1)

**DECISION — in scope:**

- Shorten a long URL into a short link and redirect visitors to the original.
- Custom alias (e.g. `choto.vabobd.top/niuna`).
- Optional expiry date; an expired link stops redirecting.
- Click stats: total clicks and clicks per day for the last 7 days.
- Delete a link without an account, using a delete token issued at creation.
- Rate limiting and URL validation to limit spam/abuse.
- Browser history: links created in this browser are listed on the page
  (localStorage), with copy, stats, and delete actions.

**DECISION — out of scope for v1:**

- Accounts, login, dashboards, password reset.
- QR codes, link editing, bulk import, API keys, teams.
- Geo/device/referrer analytics.
- A separate frontend app or mobile app.

Accounts may come in a later version; nothing in v1 should block that.

## 4. User flows

1. **Shorten:** Visitor pastes a long URL, optionally sets a custom alias
   and/or an expiry date, presses **Shorten**, and gets the short link with a
   copy button. The link also appears in "Your links" on the same page.
2. **Visit:** Anyone opening the short link is redirected (HTTP 302) to the
   original URL. The click is counted.
3. **Stats:** From "Your links" (or the stats view for a code), the visitor
   sees total clicks, last-clicked time, expiry, and a 7-day click chart.
4. **Delete:** From "Your links", the visitor deletes a link; the browser
   sends the stored delete token. After deletion the short link returns 404.
5. **Expired / missing:** An expired link shows a friendly "This link has
   expired" page (HTTP 410). An unknown code shows a friendly 404 page with a
   link back to the home page.

## 5. HTTP API

All API responses are JSON. Errors use one shape:
`{ "error": { "code": "string", "message": "string" } }`.

| Method & path | Purpose | Success | Notable errors |
|---------------|---------|---------|----------------|
| `GET /` | Home page (HTML) | 200 | — |
| `GET /healthz` | Health check | 200 `{ "status": "ok" }` | — |
| `POST /api/links` | Create a link | 201, see below | 400 invalid URL/alias/expiry, 409 alias taken, 429 rate limited |
| `GET /{code}` | Redirect to the original URL | 302 | 404 unknown, 410 expired |
| `GET /api/links/{code}/stats` | Click stats | 200, see below | 404 unknown |
| `DELETE /api/links/{code}` | Delete with token | 204 | 403 wrong/missing token, 404 unknown |

**Create request** (`POST /api/links`):

```json
{
  "url": "https://example.com/a/very/long/path",
  "alias": "niuna",
  "expires_at": "2027-01-31T00:00:00Z"
}
```

`alias` and `expires_at` are optional.

**Create response** (201):

```json
{
  "code": "niuna",
  "short_url": "https://choto.vabobd.top/niuna",
  "url": "https://example.com/a/very/long/path",
  "expires_at": "2027-01-31T00:00:00Z",
  "created_at": "2026-12-28T12:00:00Z",
  "delete_token": "<shown once; the browser stores it locally>"
}
```

**Stats response** (200):

```json
{
  "code": "niuna",
  "url": "https://example.com/a/very/long/path",
  "total_clicks": 128,
  "created_at": "2026-12-28T12:00:00Z",
  "expires_at": null,
  "last_clicked_at": "2026-12-28T15:30:00Z",
  "clicks_last_7_days": [
    { "day": "2026-12-22", "clicks": 0 },
    { "day": "2026-12-28", "clicks": 41 }
  ]
}
```

The 7-day array always contains exactly 7 entries, oldest first, with zero
for days without clicks. **DEFAULT:** day buckets use the Asia/Dhaka date.

## 6. Codes and aliases

- **DEFAULT:** Generated codes are 6 characters from base62
  (`a-zA-Z0-9`), chosen with a cryptographically secure random source.
  On collision, retry with a new code (and grow to 7 characters after
  repeated collisions).
- **DEFAULT:** A custom alias is 3–32 characters: lowercase letters, digits,
  and hyphens; it must not start or end with a hyphen. Aliases are stored
  lowercase, so uniqueness is case-insensitive for aliases.
- **DEFAULT:** Reserved words cannot be used as aliases or generated codes:
  `api`, `healthz`, `stats`, `admin`, `login`, `signup`, `about`, `help`,
  `terms`, `privacy`, `static`, `assets`, `favicon.ico`, `robots.txt`.
- Codes and aliases share one namespace; a taken name returns 409.

## 7. Data model (SQLite)

**DEFAULT** schema; migrations are plain SQL files applied at startup,
tracked with `PRAGMA user_version`. The database runs in WAL mode.

```sql
CREATE TABLE links (
  id                INTEGER PRIMARY KEY,
  code              TEXT NOT NULL UNIQUE,
  long_url          TEXT NOT NULL,
  created_at        TEXT NOT NULL,          -- ISO 8601 UTC
  expires_at        TEXT,                   -- ISO 8601 UTC, NULL = never
  total_clicks      INTEGER NOT NULL DEFAULT 0,
  last_clicked_at   TEXT,
  delete_token_hash TEXT NOT NULL           -- SHA-256 hex of the token
);

CREATE TABLE click_days (
  link_id INTEGER NOT NULL REFERENCES links(id) ON DELETE CASCADE,
  day     TEXT NOT NULL,                    -- YYYY-MM-DD, Asia/Dhaka
  clicks  INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (link_id, day)
);
```

- **Privacy (DEFAULT):** No IP addresses, user agents, or referrers are
  stored for clicks. Only counts. This is stated on the site and in the
  README.
- The delete token is 32 random bytes, shown once in the create response;
  only its SHA-256 hash is stored. The browser keeps the token in
  localStorage so the creator can delete from "Your links". Losing the
  token means the link cannot be deleted by the creator (documented in the
  UI copy, briefly).

## 8. Redirect path, cache, and click counting

This is the part that justifies C++ and produces the benchmark story.

- **DEFAULT:** An in-memory cache (`unordered_map` guarded by a
  `shared_mutex`) maps code → long URL + expiry. Redirects are served from
  the cache; SQLite is only read on a cache miss, then the entry is cached.
- **DEFAULT:** Clicks are counted in memory with atomic counters and flushed
  to SQLite in a batch every 5 seconds and once more on graceful shutdown.
  A crash can therefore lose at most a few seconds of click counts; links
  themselves are written to SQLite immediately at creation and are never
  lost this way. This trade-off is documented in the README.
- Expiry is checked on every redirect, cache hit or not. Expired links
  return 410 and are evicted from the cache; a periodic cleanup may delete
  long-expired rows (**DEFAULT:** after 30 days past expiry).
- Deleting a link removes it from SQLite and from the cache immediately.
- Redirects use **302** (not 301) so clicks keep being counted and links
  stay deletable/expirable.

## 9. Validation, rate limits, and abuse handling

A public shortener will be abused if it can be; these are v1 requirements,
not polish.

- **DEFAULT:** Only `http://` and `https://` URLs are accepted. Maximum URL
  length 2048 characters. URLs containing embedded credentials
  (`https://user:pass@host`) are rejected.
- **DEFAULT:** Links pointing back at `choto.vabobd.top` itself are rejected
  (redirect loops).
- **DEFAULT:** Rate limits per IP: creating links 10/minute; stats and
  delete 60/minute. Exceeding a limit returns 429 with a `Retry-After`
  header. Redirects are not rate limited.
- **DEFAULT:** Request body size is capped (e.g. 16 KB); malformed JSON
  returns 400, never a crash.
- **OPEN:** An abuse-report contact (e.g. an email in the footer) and a
  manual blocklist process if the demo gets abused in practice.

## 10. Frontend

- **DECISION:** One page, plain HTML/CSS/JavaScript, English UI, served by
  the C++ server from the same domain. No build step, no framework, no CDN
  dependency.
- **DEFAULT:** The HTML/CSS/JS files are embedded into the binary at build
  time, so the deployed artifact really is a single binary plus the SQLite
  file. (Serving from a `web/` folder next to the binary is the fallback if
  embedding proves awkward.)
- Page structure (one screen, one primary action):
  - Header: ChotoLink wordmark. **DEFAULT** tagline: "Long link? Make it
    choto." with one Bangla line, "লম্বা link, ছোট করে ফেলো", as the only
    Bangla copy.
  - Shorten form: URL input, optional alias and expiry fields (collapsed
    under "Options" by default), one **Shorten** button.
  - Result state: the short link, a copy button, and its stats/delete
    actions.
  - "Your links": history from localStorage with click counts refreshed
    from the stats API.
  - Stats view: total clicks, 7-day bar chart drawn with plain SVG/canvas
    (no chart library), created/expiry/last-clicked.
  - Footer: "Built with C++", GitHub link, privacy note (counts only, no
    tracking), MIT license note.
- **DEFAULT** design direction: dark, restrained background, one accent
  color, real numbers (live click counts) instead of placeholder stats,
  fully usable on mobile. Final look is approved from a screenshot before
  launch; **OPEN:** logo/wordmark treatment.
- The page must work with JavaScript errors surfaced as readable messages
  (alias taken, rate limited, invalid URL), never a silent failure.

## 11. Configuration

Environment variables only; no secrets are needed by the app itself.

| Variable | Default | Meaning |
|----------|---------|---------|
| `PORT` | `8080` | HTTP listen port |
| `BASE_URL` | `http://localhost:8080` | Public base used to build `short_url` |
| `DB_PATH` | `./chotolink.db` | SQLite file path |
| `CREATE_RATE_LIMIT` | `10` | Link creations per IP per minute |
| `THREADS` | hardware concurrency | Crow worker threads |

## 12. Repository structure (DEFAULT)

```text
chotolink/
  REQUIREMENT.md
  README.md
  LICENSE                  (MIT)
  CMakeLists.txt
  Dockerfile
  docker-compose.yml
  src/                     C++ sources (server, store, cache, ratelimit, ...)
  web/                     index.html, styles.css, app.js (embedded at build)
  tests/                   unit + integration tests
  .github/workflows/       CI: build, test, Docker image
```

- **DEFAULT:** Dependencies (Crow, nlohmann/json, SQLite, Catch2 for tests)
  are fetched/pinned through CMake so a clean machine builds with one
  command sequence documented in the README.
- GitHub work is in professional English only (commits, PRs, README).

## 13. Tests and CI

- Unit tests: code generation, alias validation, reserved words, URL
  validation, expiry logic, rate limiter, delete-token hashing.
- Integration tests against a temporary SQLite file: create → redirect →
  stats → delete; expired link returns 410; duplicate alias returns 409;
  rate limit returns 429.
- CI on every push/PR: build with warnings as errors, run tests, build the
  Docker image. **DEFAULT:** publish the image to GHCR on merge to `main`.

## 14. Deployment

- **DECISION:** Home server, Docker container, exposed as
  `choto.vabobd.top` through the existing Cloudflare Tunnel setup.
- **DEFAULT:** `restart: unless-stopped`, a healthcheck against
  `/healthz`, modest CPU/RAM limits so it cannot starve the other services
  on the home server, and the SQLite file on a named volume.
- **DEFAULT:** Backup = periodic copy of the SQLite file (WAL-safe, e.g.
  `sqlite3 .backup`) kept with Sijan's other backups.
- Known limitation, accepted in discussion: if the home server is down, the
  demo is down — the same as Sijan's other home-server backends.

## 15. Benchmark and portfolio launch

- Benchmark the redirect path (cached), link creation, and stats with a
  standard tool (e.g. `wrk` or `hey`) and publish the real numbers in the
  README: requests/second, p50/p99 latency, process RAM, plus the hardware
  and exact commands used. No invented numbers.
- README includes: what it is, a screenshot, one-command Docker run, API
  summary, architecture notes (cache, batched click flushing, single
  binary), benchmark table, and the privacy note.
- After launch: add ChotoLink to sijan.pro.bd as a project with the live
  demo link, GitHub link, and the benchmark numbers.

## 16. Build phases

Each phase ends with Sijan's approval before the next begins (**DECISION**).
**DEFAULT:** one branch and one PR per phase, Sijan reviews and merges.

1. **Foundation** — repo, CMake, Crow server with `/healthz`, embedded
   placeholder page, Docker, CI.
2. **Core** — SQLite schema, create link, generated codes, redirect with
   cache, batched click counting.
3. **Polish** — custom alias, expiry, stats API + chart, delete token, rate
   limit, browser history, final UI design, tests completed.
4. **Launch** — benchmark, README with real numbers, deploy to
   `choto.vabobd.top`, verify live, add to the portfolio.

## 17. Open items

- ~~**OPEN:** Final visual design and logo/wordmark.~~ Resolved 2026-12-28:
  Concept A "Chain-C" approved (coral `#FF5C33` on ink `#171310` / paper
  `#FAF6EF`); identity board in Figma, assets in `assets/`.
- ~~**OPEN:** Exact tagline wording.~~ Resolved 2026-12-28: "Long link? Make
  it choto." with the Bangla line "লম্বা link, ছোট করে ফেলো".
- ~~**OPEN:** Who writes the code and when the build starts.~~ Resolved
  2026-12-28: Sam implements step by step, one branch and PR per phase,
  Sijan reviews and merges; the build started with Phase 1 the same day.
- **OPEN:** Abuse-report contact and blocklist process (see §9).

## 18. Acceptance criteria for v1

- A visitor can shorten a URL at `choto.vabobd.top`, open the short link,
  and land on the original page; the click appears in stats.
- Custom alias, expiry, delete-with-token, and rate limiting behave as
  specified in §5–§9, covered by tests.
- The whole service runs as one Docker container with one SQLite file, and
  the README's one-command run works on a clean machine.
- CI is green; benchmark numbers in the README are measured, with hardware
  and commands stated.
- ChotoLink is listed on sijan.pro.bd with live demo and GitHub links.
