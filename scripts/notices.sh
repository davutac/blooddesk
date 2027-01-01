#!/bin/bash
# Writes THIRD-PARTY-NOTICES.txt and src/notices.blood: the licenses that every copy of BloodDesk comes with.
# Run it on a Mac after changing LICENSE or moving to another version of Blood, AWS-LC or Opus, whose own notices it takes.
# "blood pkg fetch" has to come first.
set -euo pipefail
cd "$(dirname "$0")/.."

blood=$(dirname "$(readlink -f "$(command -v blood)")")
# Where Blood keeps the libraries that package.blood names by their SHA-256.
awslc=$(sed -n '/target: "macos-arm64"/,/}/s/^ *sha256: "\(.*\)"$/\1/p' package.blood)
awslc=${BLOOD_PKG_CACHE:-$HOME/.cache/blood/v1/pkgs}/native/$awslc/licenses
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
line() { printf '%.0s-' {1..80}; echo; }

{
    echo "BloodDesk contains parts of Blood, its standard library and its packages. What follows is the license of"
    echo "Blood, its list of third-party works, and the Unicode license which that list refers to. The list is for"
    echo "all of Blood, so not everything in it is part of BloodDesk."
    for file in LICENSE THIRD-PARTY-NOTICES.md UNICODE-LICENSE.txt; do
        echo; line; echo "Blood: $file"; line; echo
        cat "$blood/$file"
    done
    echo; line; echo
    echo "BloodDesk also contains AWS-LC and Argon2. What follows is what they come with."
    for file in NOTICE.aws-lc LICENSE.aws-lc LICENSE.argon2; do
        echo; line; echo "AWS-LC and Argon2: $file"; line; echo
        cat "$awslc/$file"
    done
    echo; line; echo
    echo "BloodDesk also contains Opus. What follows is its license."
    echo; line; echo "Opus: COPYING"; line; echo
    cat native/opus/COPYING
} >"$work/notices"

# The texts go into the program as raw strings, which end at the first "##.
if grep -q '"##' LICENSE "$work/notices"; then
    echo "notices.sh: a license contains \"##, so src/notices.blood needs another kind of string" >&2
    exit 1
fi
{
    echo "/// The licenses that every copy of BloodDesk comes with, for \`blooddesk licenses\`. The portable program is"
    echo "/// a single file, so they have to be in it. Made by scripts/notices.sh: change nothing here by hand."
    echo "namespace bd.notices"
    echo
    echo "/// LICENSE."
    echo "pub const OWN: str = r##\"$(cat LICENSE)"
    echo "\"##"
    echo
    echo "/// THIRD-PARTY-NOTICES.txt."
    echo "pub const OTHERS: str = r##\"$(cat "$work/notices")"
    echo "\"##"
} >"$work/source"
mv "$work/notices" THIRD-PARTY-NOTICES.txt
mv "$work/source" src/notices.blood
