# Web server: small, read-only, and one file per topic

## Problem

The website needs answers from C++. The server is open to everybody, runs in a small container and sleeps when nobody visits, so it must start fast, stay small and not trust anything it receives.

## Choice

[cpp-httplib](https://github.com/yhirose/cpp-httplib), a library in one header, inside our own frame, [api.hpp](../../engine/include/qb/server/api.hpp). The frame does everything that must never be forgotten: limits, JSON in and out, errors, security headers. A handler only takes parameters and returns JSON.

To add an address, write `add_..._routes(Api&)` in one header and call it in `qb_server.cpp`.

## Limits

| What | Limit | Why |
|---|---|---|
| Body | 64 KB | Also for bodies that come in pieces without a length. The library's own limit misses those, so we count while reading |
| Threads | 8 for visitors, up to 4 for one question | One question at a time gets the extra threads; the others run on their own thread. So load never multiplies |
| One question | 2 seconds, 50 million rows, 100,000 cells (groups times functions) | The rows are known from the block statistics before anything is read. The cells are counted while they are made: one quote that lasts for hours can make millions of them |
| Address and headers | 8 KB a line, 100 lines | Without a limit, one visitor who never stops sending fills the memory. cpp-httplib has this from 0.23 on; we use 0.24 |
| Pricer, backtester, labs | 2 at work, 2 waiting up to 8 seconds, the rest hear "busy" (503) | Each one waiting holds a thread. The quick addresses must stay reachable |
| Connection | One request | An idle visitor would block one of 8 threads. And the rest of a refused body can never be read as the next request |

## Why

- **Mistakes of ours stay in the log.** A visitor gets "Something went wrong", never a path or a message from inside.
- **The data on the public site is made up.** `qb_make_demo` builds it while the container is built, from a fixed seed, so real market data is never published. The site has twelve invented companies. Without `--stocks 12` the program makes only the first three, ACME, BOLT and CRUX, and those trade the same days either way: the score of "Ask the tape" was measured on them.
- **Prepared questions are checked at the start.** If one no longer fits the data, the server refuses to start, and we notice before a visitor does.

## What it costs us

- The book at one moment is worked out by playing the day from the start. That takes longer the later the moment is. Saved copies of the book would fix this and are not worth it for made-up days.
- No encryption and no compression here: the web host in front does both.

## How to check it

`test_server_http.cpp` starts the server on a real port with a small database on disk. It checks the answers against the slow engine, the book against LatencyEngine's own, bodies that are too long in both ways, and 8 visitors at once.
