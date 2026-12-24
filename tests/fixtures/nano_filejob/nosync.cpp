// Linked into the host builds of Nano's multi-source tests (tests/unit/test_nano_units.py): a sync()
// that flushes nothing. On a build host a global sync() flushes every mount, a VM's 9P and FUSE ones
// too, and can wait for good on one that never answers; a test stuck there cannot be killed. The copy
// engine's own flush goes through nanofilejob::Hooks::syncAll, which its end-to-end test sets; this
// keeps any other call from reaching the host's. Defined here, it is the one the program links.
extern "C" void sync(void) noexcept {}
