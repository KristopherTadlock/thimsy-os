// parity-01: Android's setup.sh trigger. On Linux the wizard's installing step waits for the
// deferred boot work (platform/seams/SetupInstall.h) and nothing listens for this key, so a
// stray write (an old build, a script) is refused and logged once rather than passing silently.
    {"persist.gammaos.setupwizard_run", "1", Action::Refuse, "", ""},
