# Releasing

How a release of FLOPOS is numbered, written up and made.

## Contents

| Section | Parts |
|---|---|
| [Version numbers](#version-numbers) | |
| [The changelog](#the-changelog) | |
| [Usage examples](#usage-examples) | [Make a release](#make-a-release) |
| [What make release does](#what-make-release-does) | |

## Version numbers

A version is `MAJOR.MINOR.PATCH`, kept in the file `VERSION`.\
`version` at FLOPOS's prompt says which one is running.

| Part | When it goes up |
|---|---|
| Major | For a new era, such as 2.0. |
| Minor | For new things. |
| Patch | For fixes. |

## The changelog

`CHANGELOG.md` holds every release, newest first. Its top heading is `## Unreleased`.

Whenever a user would notice a change, add a line under `### FEATURES`, `### BUG FIXES` or `### SECURITY FIXES`.\
Write it in plain words, as the user sees it: "Hebrew is drawn right to left".

## Usage examples

### Make a release

1. Remake the trusted authorities, and check them:

   ```sh
   python3 -I tools/build/mkroots.py --fetch build/roots
   python3 -I test/rootstest.py
   ```

   It prints what changed against the last list. Commit `data/roots.dat` and `data/withdrawn.dat`.
2. Read the `## Unreleased` part of `CHANGELOG.md` and add any change(s) it is missing.\
   `make release` will add it to what's to become the public official release notes.
3. Make the release. `PART` is `major`, `minor` or `patch`.

   ```sh
   make release PART=major
   ```

4. Commit what `make release` changed, on your work branch, not on main:

   ```sh
   git add VERSION CHANGELOG.md src/kernel/gen/version.h
   git commit -m "Release X.Y.Z"
   ```

5. Squash everything into a single commit on main. `BRANCH` is your work branch:

   ```sh
   git fetch origin
   git switch -C main origin/main
   git merge --squash BRANCH
   git commit -m "Release X.Y.Z"
   ```

6. Tag it `vX.Y.Z`:

   ```sh
   git tag vX.Y.Z
   ```

7. Push only main and the tag:

   ```sh
   git push origin main vX.Y.Z
   ```

8. On GitHub, make a release from the tag and attach `releases/flopos-X.Y.Z.zip`. Its notes are in `releases/flopos-X.Y.Z.txt`.\
   Attach only the zip, never the image alone, because the licences have to come along with it.

Work and testing stay on your own PC. The dev branch and every other branch are never pushed.

## What make release does

`make release` runs these five steps in order.\
Nothing starts while `## Unreleased` is empty, and no commit is made.

| Step | What happens |
|---|---|
| 1. The version goes up | `VERSION` and `src/kernel/gen/version.h` get the new number. |
| 2. The image is built | Everything is built again from clean. |
| 3. The image is saved in `releases/` | As `releases/flopos-X.Y.Z.img`, with its `.img.used`.<br>Every release's image stays there, so any of them can be written to a floppy again. |
| 4. The zip is made | `releases/flopos-X.Y.Z.zip` holds the image, the README, `LICENSE` and everything in `licenses/`. |
| 5. The notes are moved | The `## Unreleased` notes go under the new version, with today's date.<br>They are also written to `releases/flopos-X.Y.Z.txt`. |
