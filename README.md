<img src="assets/icon.png" width="64" height="64" alt="">

# BloodDesk

A small, fast remote desktop for macOS and Windows, written in [Blood](https://github.com/anomalyco/blood).

Start it on two computers on the same network. Each one shares itself and lists the other. Double-click
a computer to open it in a tab.

- Hardware-encoded video in AV1 or HEVC, up to 120 pictures a second, with HDR
- Sound, a shared text clipboard, and up to eight visitors at once
- Encrypted, with a password that is new after every visit unless you set your own
- Visits without an open window, and without a monitor on Windows

## Install

| | Download |
|---|---|
| macOS 15+, Apple silicon | [Disk image](https://github.com/davutac/blooddesk/releases/latest/download/BloodDesk-mac-arm64.dmg) |
| Windows 10 or 11, x64 | [Setup](https://github.com/davutac/blooddesk/releases/latest/download/BloodDesk-windows-setup.exe) or [portable](https://github.com/davutac/blooddesk/releases/latest/download/BloodDesk-windows-portable.exe) |

Both need a graphics chip that handles AV1 or HEVC.

The Windows files have no certificate, so Windows warns about them the first time. On a Mac you want to
control, allow Screen Recording and Accessibility when BloodDesk asks.

## Good to know

- It connects directly, without a relay. Across the internet you need a VPN or an open UDP port 47800.
- The cryptography comes from Blood's standard library, which **has not been audited**.

[Using BloodDesk](docs/usage.md) explains every feature and limit, and [Building BloodDesk](docs/building.md)
how to build and release it.

## License

Copyright 2026 davutac. Licensed under the [GNU General Public License v3.0](LICENSE) only.
[Third-party notices](THIRD-PARTY-NOTICES.txt) cover what BloodDesk is made with, and `blooddesk licenses`
shows both.

Created in [T3 Code](https://t3.codes).
