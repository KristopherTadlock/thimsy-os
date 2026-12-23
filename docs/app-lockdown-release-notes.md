# Release notes: app lockdown

For the release that takes the branches `android-app-lockdown` and `android-quick-resume-user` (the build after test 57). Not built or run on a device yet; keep what the device checks in TODO.md confirm.

- **Every computer must be allowed once for adb**, also one that worked before the update. Plug it in, answer Nano's question with Allow, and tick "Always". Without a working screen: `adb devices` on the computer, then hold Volume Up and Volume Down for five seconds.
- Apps on the device can't use adb on it any more. Shizuku and tools like it stop working.
- Installed apps can no longer change the system's settings behind its back, uninstall or clear other apps, start an update or a setup, or pretend to be a controller. The apps Thimsy ships work as before; if one doesn't, please report it.
- The passwords of network shares and scraper accounts moved to where apps can't read them. Nothing needs to be typed again. After going back to an older build they are empty.
- Quick Resume runs its game as an ordinary user, no longer inside the system's own menu. A game that crashes while it resumes opens in RetroArch instead of leaving a black screen. A core that saves its game in an unusual place may start without that save in the short preview; RetroArch, which takes over, has it as always.
- Factory Reset in Nano, which did nothing, opens Android's own page. It still asks before anything is erased.
- SeedlessDS and Joey64 can read the whole storage and the card like the other emulators.
- A VPN app or another program that redirects the device's network could make a connection of its own look like a computer's; it would still have to be allowed.
