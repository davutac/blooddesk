---
name: release
description: Release a new version of BloodDesk. Covers choosing the version, tagging it, following the Release workflow and checking the published files. Use when the user asks to release, ship, cut or publish a version, bump the version, or fix a release that failed.
---

# Release BloodDesk

A release is a commit that changes `VERSION` in `src/update.blood`, with a tag `v<version>` on it. Pushing
the tag starts `.github/workflows/release.yml`, which builds, signs, notarizes and publishes. Never build or
upload release files by hand.

You cannot take a release back. Installed copies offer it as an update once it is published, and they only
install higher versions. Fix a bad release with a newer one.

## 1. See what would ship

```sh
git fetch origin --tags
git status -sb
last=$(gh release view --json tagName -q .tagName)
git log --oneline "$last"..HEAD
git diff --stat "$last"..HEAD
```

Release from a clean `main` that is level with `origin/main`. Ask the user before you include uncommitted
changes or unpushed commits they did not mention. If users would notice none of the changes since `$last`,
tell the user before you continue.

## 2. Choose the version

Use three plain numbers. The updater cannot read a suffix like `-beta`, and the workflow would publish that
tag as the latest release.

If the user did not name a version, suggest one and wait for them to confirm it:

- **Patch** for fixes or a single feature. 0.5.3 and 0.6.1 each added one feature.
- **Minor** for a larger batch. 0.6.0 had ten pull requests.

## 3. Check the exchange

Every released version talks to `exchange.blooddesk.app`. The workflow does not deploy it.

```sh
git diff --stat "$last"..HEAD -- exchange/src exchange/cloudflare.config.ts exchange/package.json
git diff "$last"..HEAD -- src/code.blood src/p2p.blood src/wire.blood
```

If the new version needs a change to the exchange, deploy that change before you push the tag. It must also
work for the versions already released. Run `npm test` and `npm run check` in `exchange/`, then ask the user
before you run `npm run deploy`. A request to release does not cover a production deploy.

If `VERSION` changed in `src/p2p.blood` or `src/wire.blood`, tell the user that old and new copies may be
unable to connect to each other.

## 4. Test

```sh
blood test && blood check && blood lint
```

Run every test on this computer. The workflow skips the tests tagged `video` and runs no tests on Windows.

`blood --version` should match `BLOOD_VERSION` in the workflow. If Blood or `LICENSE` changed, run
`scripts/notices.sh` and commit the result before the release commit. Otherwise the macOS job fails.

## 5. Commit, tag and push

Change only the `VERSION` line in `src/update.blood`. The packaging scripts and the workflow read the version
from that line.

```sh
version=X.Y.Z
sed -i '' "s/^pub const VERSION: str = \".*\"$/pub const VERSION: str = \"$version\"/" src/update.blood
git diff    # exactly one line
git commit -m "chore: release $version" src/update.blood    # plus the usual attribution lines
git tag "v$version"
git push --atomic origin main "v$version"
```

Commit to `main` without a pull request, and use a lightweight tag. With `--atomic`, GitHub rejects the tag
if it rejects `main`.

## 6. Follow the workflow

The run takes about four minutes and may take a few seconds to appear.

```sh
run=$(gh run list --workflow release.yml --branch "v$version" --limit 1 --json databaseId -q '.[0].databaseId')
gh run watch "$run" --exit-status
```

Run the watch in the background. If the run fails, read `gh run view "$run" --log-failed` to find the cause:

- **A download, a runner or Apple's notary service failed.** Run `gh run rerun "$run" --failed`. This is safe
  even if the release exists, because the workflow replaces its files.
- **The code or the workflow is wrong.** A rerun builds the same commit again, so fix the problem on `main`
  and release the next patch version. Moving the tag needs a force push. Do that only if the user asks, and
  never after the release is published.
- **A secret is missing or expired.** Ask the user to renew it. `docs/building.md` lists what each secret is.
  Never print a secret. Never replace `BLOODDESK_UPDATE_KEY`, because installed copies reject files signed
  with any other key.

## 7. Check what was published

```sh
gh release view "v$version" --json isDraft,assets,body -q '.isDraft, (.assets[].name), .body'
curl -fsSL https://github.com/davutac/blooddesk/releases/latest/download/release.txt
```

The release must not be a draft, and it must have these files:

- `BloodDesk-mac-arm64.dmg`
- `BloodDesk-mac-arm64.zip`
- `BloodDesk-windows-portable.exe`
- `BloodDesk-windows-setup.exe`
- `release.txt`

Installed copies read `release.txt` to find updates. It must begin with `blooddesk <version>` and end with a
`seal` line.

GitHub writes the release notes from the titles of the merged pull requests. Do not edit them. They leave out
commits pushed straight to `main`, so tell the user about any that matter.

Finish by giving the user the version, a link to the release and a short list of what changed.
