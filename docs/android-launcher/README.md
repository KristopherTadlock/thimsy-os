# Android launcher: pull requests

The main design is [android_launcher_design.md](../../android_launcher_design.md), with emulator files and cards in [android_launcher_storage_plan.md](../../android_launcher_storage_plan.md).

Each pull request starts with its design document only. Its code follows in the same pull request after the review. AL numbers are the order of the plan; the links go to GitHub.

Up to AL-09 the base is `android-launcher`. AL-09 merges that branch into `linux-next`, and the later ones are then retargeted there. The first public release comes after stage 5.

## Stage 0: Device checks

| | Pull request | Depends on |
|---|---|---|
| AL-01 | [Device checks app](https://github.com/KristopherTadlock/thimsy-os/pull/174) | none |

## Stage 1: Proof

| | Pull request | Depends on |
|---|---|---|
| AL-02 | [Build Nano's shared core for Android apps](https://github.com/KristopherTadlock/thimsy-os/pull/175) | none |
| AL-03 | [Feature switches for each platform](https://github.com/KristopherTadlock/thimsy-os/pull/176) | AL-02 |
| AL-04 | [Folder locations come from the platform](https://github.com/KristopherTadlock/thimsy-os/pull/177) | AL-02 |
| AL-05 | [Window and graphics surface behind the platform](https://github.com/KristopherTadlock/thimsy-os/pull/178) | AL-02 |
| AL-06 | [Staying open after a game starts](https://github.com/KristopherTadlock/thimsy-os/pull/179) | AL-05 |
| AL-07 | [One source for controller and touch input](https://github.com/KristopherTadlock/thimsy-os/pull/180) | AL-02 |
| AL-08 | [The app: home screen, controller and first game](https://github.com/KristopherTadlock/thimsy-os/pull/181) | AL-02, AL-03, AL-04, AL-05, AL-06, AL-07 |

## Stage 2: Into linux-next

| | Pull request | Depends on |
|---|---|---|
| AL-09 | [Checks on every change, and the merge into linux-next](https://github.com/KristopherTadlock/thimsy-os/pull/182) | AL-08 |

## Stage 3: First usable launcher

| | Pull request | Depends on |
|---|---|---|
| AL-10 | [Launching emulators from an ordinary app](https://github.com/KristopherTadlock/thimsy-os/pull/183) | AL-08 |
| AL-11 | [First-run setup, storage and the library](https://github.com/KristopherTadlock/thimsy-os/pull/184) | AL-08, AL-10 |
| AL-12 | [System rows, Applications, and Access & Features](https://github.com/KristopherTadlock/thimsy-os/pull/185) | AL-03, AL-08 |
| AL-13 | [Scraper in the app](https://github.com/KristopherTadlock/thimsy-os/pull/186) | AL-09, AL-11 |
| AL-14 | [All themes in the app](https://github.com/KristopherTadlock/thimsy-os/pull/187) | AL-08 |
| AL-15 | [Signing, releases and updates](https://github.com/KristopherTadlock/thimsy-os/pull/188) | AL-09 |

## Stage 4: Over a game

| | Pull request | Depends on |
|---|---|---|
| AL-16 | [One list of game actions](https://github.com/KristopherTadlock/thimsy-os/pull/189) | AL-03, AL-12 |
| AL-17 | [Game functions in the Quick Menu, on every platform](https://github.com/KristopherTadlock/thimsy-os/pull/190) | AL-16 |
| AL-18 | [Quick Menu over a running game](https://github.com/KristopherTadlock/thimsy-os/pull/191) | AL-08, AL-12 |
| AL-19 | [RetroArch by its network commands](https://github.com/KristopherTadlock/thimsy-os/pull/192) | AL-16, AL-18 |
| AL-20 | [Hotkeys on ordinary Android](https://github.com/KristopherTadlock/thimsy-os/pull/193) | AL-16, AL-18, AL-19 |
| AL-21 | [Button Map in the launcher](https://github.com/KristopherTadlock/thimsy-os/pull/194) | AL-16, AL-18 |
| AL-22 | [Commands and settings for our own emulators](https://github.com/KristopherTadlock/thimsy-os/pull/195) | AL-16 |
| AL-23 | [Test: pressing an emulator's own menu](https://github.com/KristopherTadlock/thimsy-os/pull/196) | AL-16, AL-18 |

## Stage 5: Emulator setup

| | Pull request | Depends on |
|---|---|---|
| AL-24 | [Reaching emulator files safely](https://github.com/KristopherTadlock/thimsy-os/pull/197) | AL-04, AL-10 |
| AL-25 | [Emulator settings: keep, preview, back up, undo](https://github.com/KristopherTadlock/thimsy-os/pull/198) | AL-24 |
| AL-26 | [Saves and settings on a card](https://github.com/KristopherTadlock/thimsy-os/pull/199) | AL-11, AL-24, AL-25 |
| AL-27 | [Installing emulators from the launcher](https://github.com/KristopherTadlock/thimsy-os/pull/200) | AL-10, AL-25 |
| AL-28 | [Setup over USB from the Thimsy installer](https://github.com/KristopherTadlock/thimsy-os/pull/201) | AL-15, AL-27 |

## Stage 6: Root

| | Pull request | Depends on |
|---|---|---|
| AL-29 | [Root helper](https://github.com/KristopherTadlock/thimsy-os/pull/202) | AL-16, AL-18, AL-24 |
| AL-30 | [Controller changes in every game (root)](https://github.com/KristopherTadlock/thimsy-os/pull/203) | AL-07, AL-29 |
