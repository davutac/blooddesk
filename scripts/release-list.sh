#!/bin/bash
# Writes release.txt for the files in a folder: what a release has, and a signature that BloodDesk asks for
# before it installs any of it. The private key, as PEM, comes from BLOODDESK_UPDATE_KEY. Needs OpenSSL 3.
set -euo pipefail
folder=$(cd "$1" && pwd)
cd "$(dirname "$0")/.."

version=$(sed -n 's/^pub const VERSION: str = "\(.*\)"$/\1/p' src/update.blood)
known=$(sed -n 's/^const KEY: str = "\(.*\)"$/\1/p' src/update.blood)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
hex() { od -An -v -tx1 | tr -d ' \n'; }
key() { printf '%s\n' "$BLOODDESK_UPDATE_KEY"; }

# Copies out there would turn down whatever another key has signed.
if [ "$(openssl pkey -in <(key) -pubout -outform DER | tail -c 32 | hex)" != "$known" ]; then
    echo "release-list.sh: BLOODDESK_UPDATE_KEY is not the key that src/update.blood names" >&2
    exit 1
fi

{
    echo "blooddesk $version"
    for file in BloodDesk-mac-arm64.dmg BloodDesk-mac-arm64.zip BloodDesk-windows-portable.exe BloodDesk-windows-setup.exe; do
        sum=$(openssl dgst -sha256 -r "$folder/$file" | cut -d ' ' -f 1)
        echo "$sum $(($(wc -c <"$folder/$file"))) $file"
    done
} >"$work/list"
openssl pkeyutl -sign -rawin -inkey <(key) -in "$work/list" -out "$work/seal"
{ cat "$work/list"; echo "seal $(hex <"$work/seal")"; } >"$folder/release.txt"
# Without the seal: everyone can read what a trial run prints, and nothing it signs should leave it.
cat "$work/list"
