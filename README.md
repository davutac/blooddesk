<img src="assets/icon.png" width="64" height="64" alt="">

# BloodDesk

A small, fast remote desktop for macOS and Windows, written in [Blood](https://github.com/anomalyco/blood).

Start it on two computers on the same network. Each one shares itself and lists the other. Double-click
a computer to open it in a tab, and drag the tab out to give it a window of its own. Drop it on
another computer’s picture instead to [see both side by side](docs/usage.md).

With [Tailscale](docs/usage.md#tailscale) on both, they also list each other wherever they are.

On different networks without it, [get a code](docs/usage.md#over-the-internet) on one computer, type it on the other,
and click Allow. There’s no account and no manual port forwarding.

- Hardware-encoded video in AV1 or HEVC, up to 120 pictures a second, with HDR, and in H.264 for older computers, on
  Windows also [without a graphics chip for it](docs/usage.md)
- Sound, a shared clipboard for text and pictures, and up to eight visitors at once
- [Files](docs/usage.md#files) and folders that you drag onto the picture and drop where they belong, or copy on one of the
  computers and paste on the other, for visitors you allow that
- [Terminals](docs/usage.md#terminal) of the other computer in tabs below its picture, for visitors you allow that
- [Actions](docs/usage.md#actions) such as Ctrl+Alt+Del, locking the screen or a restart
- Encrypted, with a password that is new after every visit that used it, unless you set your own
- Visits without an open window, and without a monitor on Windows

## Install

| | Download |
|---|---|
| macOS 15+, Apple silicon | [Disk image](https://github.com/davutac/blooddesk/releases/latest/download/BloodDesk-mac-arm64.dmg) |
| Windows 10 or 11, x64 | [Setup](https://github.com/davutac/blooddesk/releases/latest/download/BloodDesk-windows-setup.exe) or [portable](https://github.com/davutac/blooddesk/releases/latest/download/BloodDesk-windows-portable.exe) |

BloodDesk is made for graphics chips that handle AV1, HEVC or H.264: the shared computer has to encode it, and the other one
to decode it. Not every chip can do both: a GeForce GT 1030, for example,
[has no encoder](https://developer.nvidia.com/video-encode-decode-support-matrix). Where one cannot, Windows lets the
processor do it. That is slower, warms up the computer and drains its battery.

The Windows files have no certificate, so Windows warns about them the first time. On a Mac you want to
control, allow Screen Recording and Accessibility when BloodDesk asks.

## Good to know

- Visits over the internet use direct IPv4 or IPv6. BloodDesk can ask your own router for a temporary
  UDP port using PCP or NAT-PMP, or have both routers open for each other. Both computers try every
  route they have. If none works, as between some mobile or company networks, the visit cannot start.
  Only a [server of your own](docs/self-hosting.md#the-relay) can carry it then.
- A [small online service](docs/usage.md#over-the-internet) introduces two computers that share a code. It
  sees their IP addresses, but never the code, the screen or a password. A public server of Cloudflare
  tells them which address their router shows. You can [run your own server](docs/self-hosting.md) instead of
  both.
- BloodDesk does not use Blood's own cryptography packages, which Blood itself calls unaudited. It uses C
  libraries instead: [AWS-LC](https://github.com/aws/aws-lc), and for passwords and codes also the reference
  implementation of [Argon2](https://github.com/P-H-C/phc-winner-argon2). How BloodDesk uses them
  **has not been audited** either.

[Using BloodDesk](docs/usage.md) explains every feature and limit, and [Building BloodDesk](docs/building.md)
how to build and release it.

## License

Copyright 2026 davutac. Licensed under the [GNU General Public License v3.0](LICENSE) only.
[Third-party notices](THIRD-PARTY-NOTICES.txt) cover what BloodDesk is made with, and `blooddesk licenses`
shows both.

Created in [T3 Code](https://t3.codes).
