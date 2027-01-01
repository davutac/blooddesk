# Building BloodDesk

## Build

| | Command | Result |
|---|---|---|
| macOS 15+, Apple silicon | `scripts/package-mac.sh` | `dist/BloodDesk.app` |
| Windows 10 or 11, x64 | `powershell -ExecutionPolicy Bypass -File scripts/package-windows.ps1` | `dist\BloodDesk.exe` |

Both need Blood 0.0.30. The Mac needs Apple Clang 17 or Clang 18, or newer. Windows needs Clang 16 or newer,
`lld-link`, the MSVC C++ Build Tools and a Windows SDK. Run `blood pkg fetch` once before the first build.
It also gets AWS-LC and Argon2, already built, and checks them against the SHA-256 in `package.blood`.
Opus is built along with BloodDesk, from the submodule `native/opus`: clone with `--recurse-submodules`, or run
`git submodule update --init` in each checkout and worktree, also after pulling a change to it.
The Windows version has been tried on Windows 11 with an NVIDIA card, in both directions with a Mac.

With `--release` on macOS and `-Release` on Windows, the scripts also make the files of a release. On
Windows that needs Inno Setup 6.

While you work on it: `blood test`, then `blood check`, `blood lint` and
`blood build -o build/blooddesk`. `blood test --skip-tag video` leaves out what needs a graphics chip,
and `blood test --skip-tag node` the one test that has the server in `exchange/server/` pass on a code and
carry a visit, which needs Node 26.

GitHub tests and builds every pull request on both systems, without the tests that need a graphics chip, and
tests the exchange (`.github/workflows/check.yml`).

The tests in `src/internet_tests.blood` run a host and a viewer with a synthetic picture. They
exercise the background host, temporary UDP leases, reverse connections, several kinds of NAT, IPv6, and
what happens when IPv4 or IPv6 is blocked, over loopback. They make up the address server, exchange
codes in memory, and never contact your router or the internet.
`src/gateway_tests.blood` checks the router protocol, expiry, renewal and removal, and
`src/stun_tests.blood` the protocol of the address server (`SERVER` in `src/stun.blood`). To check a real
router pair, use two computers on different networks and follow
[Over the internet](usage.md#over-the-internet). Confirm that Decline keeps the visitor out, then
start over with a new code and verify video and disconnect.

After changing `LICENSE` or moving to another version of Blood, AWS-LC or Opus, run `scripts/notices.sh` on a Mac. It renews the
license notices that every download comes with.

## The exchange

`exchange/` is the Cloudflare Worker that introduces two computers with the same code. It needs Node 26
and [`cf`](https://developers.cloudflare.com/cf/), which `npm ci` installs. In that folder:

| Command | |
|---|---|
| `npm test` and `npm run check` | test and check it |
| `npm run dev -- --port 8787` | run it on this computer |
| `npm run deploy` | put it online at `exchange.blooddesk.app` |
| `docker compose up -d --build` | run it on a [server of your own](self-hosting.md) |

The rules are in `src/rooms.ts` and `src/request.ts`, which both share. `src/index.ts` is only for Cloudflare.
`server/` is only for Docker: Node without any packages, an answer to STUN requests, and the relay, which `src/relay.blood` talks to. `npm test` runs the
first in Cloudflare's runtime and the second in Node.

One Durable Object keeps all codes in memory, so the number of objects never grows and nothing stays
behind. Never use its storage: Cloudflare can restore that for 30 days. If the object restarts, hosts
that still wait for a reply open their codes again. Logs and traces are off, because they would record
who used it.

It only answers over HTTPS, unless the owner of a server [wants otherwise](self-hosting.md#without-a-domain), and it limits everyone who asks:

| Who | At most |
|---|---|
| Someone without a place in a room, who may be guessing codes | 60 requests a minute, and 600 for their network |
| One address | 20 open codes, and 200 for its network |
| Everyone together | 20,000 open codes |
| Any address, before it reaches the object | about 1,200 requests a minute, and 12,000 for its network |

An address is an IPv4 address or an IPv6 /64, a network an IPv4 /24 or an IPv6 /48. A visit needs about
four requests of the first kind. The two computers in a room are only subject to the last row.

A server of your own turns down everyone without [its key](self-hosting.md#the-key) before any of this. It
also closes connections that take longer than 10 seconds for a request. Without HTTPS, it keeps at most 200
open for one address, 1,000 for its network and 5,000 in all.

The address is `EXCHANGE` in `src/code.blood`. Every released version looks there, so keep it working,
and put it online before releasing a version that needs it.

## Release

1. Set `VERSION` in `src/update.blood` and commit that.
2. Tag the commit with the same number and push the tag: `git tag v0.2.0 && git push origin v0.2.0`.

GitHub then builds for both systems, has Apple look the Mac version over, and publishes the release. It
becomes the latest one only when every file is there.

It needs these secrets, in the repository's environment "Prod":

| Secret | Value |
|---|---|
| `APPLE_CSC_LINK` | the "Developer ID Application" certificate with its key, as a .p12 file in base64 |
| `APPLE_CSC_KEY_PASSWORD` | the password of that file |
| `APPLE_ID` | the Apple ID of the developer account |
| `APPLE_APP_SPECIFIC_PASSWORD` | an app-specific password for it |
| `APPLE_TEAM_ID` | the team of the certificate |
| `BLOODDESK_UPDATE_KEY` | the private half of `KEY` in `src/update.blood`, as PEM |

Keep a copy of the last one somewhere safe. Installed copies accept only what it has signed, so without
it nobody gets an update again without downloading BloodDesk anew. The Windows version has no certificate:
Windows warns about both of its files the first time they start.

Updates and the download links need the repository to be public: BloodDesk asks GitHub without signing in.
