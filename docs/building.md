# Building BloodDesk

## Build

| | Command | Result |
|---|---|---|
| macOS 15+, Apple silicon | `scripts/package-mac.sh` | `dist/BloodDesk.app` |
| Windows 10 or 11, x64 | `powershell -ExecutionPolicy Bypass -File scripts/package-windows.ps1` | `dist\BloodDesk.exe` |

Both need Blood 0.0.26 and Clang 16 or newer. Windows also needs `lld-link`, the MSVC C++ Build Tools
and a Windows SDK. Run `blood pkg fetch` once before the first build. The Windows version has been tried
on Windows 11 with an NVIDIA card, in both directions with a Mac.

With `--release` on macOS and `-Release` on Windows, the scripts also make the files of a release. On
Windows that needs Inno Setup 6.

While you work on it: `blood test`, then `blood check`, `blood lint` and
`blood build -o build/blooddesk`. `blood test --skip-tag video` leaves out what needs a graphics chip.

The tests in `src/internet_tests.blood` run a host and a viewer with a synthetic picture. They
exercise the background host, temporary UDP leases, reverse connections and IPv6 over loopback.
They reject DNS requests and never contact your router. `src/gateway_tests.blood` checks the
router protocol, expiry, renewal and removal. To check a real router pair, use two computers on different networks
and follow [Over the internet](usage.md#over-the-internet). Confirm that cancelling before the
password prevents admission, then start over with a fresh invite and verify video and disconnect.

After changing `LICENSE` or moving to another version of Blood, run `scripts/notices.sh`. It renews the
license notices that every download comes with.

## Release

1. Set `VERSION` in `src/update.blood` and commit that.
2. Tag the commit with the same number and push the tag: `git tag v0.2.0 && git push origin v0.2.0`.

GitHub then builds for both systems, has Apple look the Mac version over, and publishes the release. It
becomes the latest one only when every file is there. To try all of that without publishing, start the
Release workflow by hand on a branch.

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
