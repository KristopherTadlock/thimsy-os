// UPDATER (CU-UPDATER; linux/docs/update.md): Nano's System Update stages a file with Android's
// trigger key; on Linux it becomes thimsy-session's "update" request (its Update module runs
// thimsy-update apply on the file named by sys.gammaos.ota.package). The reset lets the next
// staging write 1 again as a change.
    {"sys.gammaos.ota.prestage", "1", Action::Session, "update", "0"},
