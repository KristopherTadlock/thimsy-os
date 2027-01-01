/* Native T820 unlock tool: shared core interface.
 *
 * One chipset, one sequence (see installer/docs/native-unlock-tool.md).
 * The platform seam is the transport vtable; everything above it —
 * framing, checksums, the state machine — is shared C.
 */
#ifndef THIMSY_UNLOCK_H
#define THIMSY_UNLOCK_H

#include <stddef.h>
#include <stdint.h>

/* T820 constants. Validated, not configurable. */
#define T820_USB_VID 0x1782
#define T820_USB_PID 0x4d00
#define T820_EXEC_ADDR 0x65012f48u
#define T820_STUB_FILE "custom_exec_no_verify_65012f48.bin"
#define T820_FDL_COUNT 5

struct t820_payload {
    const char *file;
    uint32_t addr;
};

/* The exact payload set and load addresses of the published sequence. */
extern const struct t820_payload t820_payloads[T820_FDL_COUNT];

struct unlock_plan {
    char device[64]; /* catalog id; one of the six T820 devices */
    /* Explicit mistaken-selection gate: must repeat `device` exactly.
     * Download mode cannot identify the chip (see protocol.c), so the
     * caller must name the selected model twice; a mismatch or a
     * missing confirmation refuses before any device I/O. */
    char confirm_device[64];
    int wait_seconds;
    uint32_t exec_addr;
    struct {
        char file[64];
        uint32_t addr;
    } fdl[T820_FDL_COUNT];
    int nfdl;
    int exec; /* trailing `exec` present */
};

/* Stage exit codes: 0 only after the final exec reply. */
enum unlock_stage {
    UNLOCK_OK = 0,
    UNLOCK_ERR_USAGE = 2,
    UNLOCK_ERR_CAPTURE = 3,
    UNLOCK_ERR_HANDSHAKE = 4,
    UNLOCK_ERR_STUB = 5,
    UNLOCK_ERR_FDL1 = 6,
    UNLOCK_ERR_PAYLOAD = 7,
    UNLOCK_ERR_EXEC = 8,
    UNLOCK_ERR_FILE = 9,
    /* Connected hardware failed the pre-stub identity checks
     * (BootROM version reply); nothing was sent beyond the sync. */
    UNLOCK_ERR_IDENTITY = 10,
};

typedef void (*unlock_log_fn)(void *ctx, const char *line);

/* Monotonic milliseconds for log timestamps and deadlines. */
uint64_t unlock_now_ms(void);

/* How a capture may treat a device that is already present.
 * FRESH (initial capture): a device present at arm time is a stale
 * BootROM window from an earlier plug-in and must not be captured;
 * the transport waits for it to disappear, then for a fresh
 * absent->present transition. REOPEN (handshake retry, FDL1
 * re-enumeration): the device is legitimately already present, so
 * presence is accepted — but the open still waits for the
 * enumeration to settle (see the capture gate below). */
enum unlock_capture_mode {
    UNLOCK_CAPTURE_FRESH = 0,
    UNLOCK_CAPTURE_REOPEN = 1,
};

/* Settle window: the same device identity must be seen on scans
 * spanning at least this long before the transport opens it.
 * Opening mid-enumeration is how the host ends up writing sync bytes
 * into a stale COM handle the device never answers (2026-12-31
 * probe: captured COM17, BootROM silent); spd_dump's flashing path
 * already settles ~300 ms, this is the same cure for the unlock
 * tool. */
#define UNLOCK_SETTLE_MS 400

/* Capture gate: the absent->present + settle state machine shared by
 * both transports (Windows serial, libusb) so the policy is written
 * and tested once. The transport scans, then feeds each scan here:
 * `present` says any 1782:4d00 node exists; `candidate` is a stable
 * identity string for an openable node (instance id + port + driver
 * service on Windows, bus/address/port path on libusb), or NULL when
 * present-but-not-openable (another driver) or absent. */
enum unlock_gate_decision {
    UNLOCK_GATE_WAIT_ABSENT = 0, /* present at arm; wait for unplug */
    UNLOCK_GATE_WAIT_PRESENT,    /* nothing (openable) yet */
    UNLOCK_GATE_WAIT_SETTLE,     /* candidate seen, not yet stable */
    UNLOCK_GATE_OPEN_NOW,        /* candidate stable: open it */
};

/* Events the transport logs (bitmask from unlock_capture_gate_observe). */
#define UNLOCK_GATE_EVENT_PRESENT_AT_ARM 0x01
#define UNLOCK_GATE_EVENT_BECAME_ABSENT 0x02
#define UNLOCK_GATE_EVENT_FIRST_SEEN 0x04
#define UNLOCK_GATE_EVENT_IDENTITY_CHANGED 0x08
#define UNLOCK_GATE_EVENT_SETTLED 0x10

struct unlock_capture_gate {
    int mode;          /* enum unlock_capture_mode */
    int armed;         /* first scan observed */
    int need_absent;   /* FRESH and present at arm: unplug first */
    char candidate[640];
    uint64_t candidate_since_ms;
};

void unlock_capture_gate_init(struct unlock_capture_gate *gate, int mode);
enum unlock_gate_decision unlock_capture_gate_observe(
    struct unlock_capture_gate *gate, int present, const char *candidate,
    uint64_t now_ms, int *events_out);

struct transport {
    void *ctx;
    /* Wait up to wait_seconds for the download-mode device and open
     * it, honoring the capture mode and settle gate above. May be
     * called again after close() to reopen (fresh enumeration each
     * time; never a remembered port/handle). On success fills
     * describe (the engine's connection-evidence wording, e.g.
     * "connected through Unisoc's driver (COM5)") and returns 0. */
    int (*wait_open)(void *ctx, int wait_seconds, int mode, char *describe,
                     size_t describe_len, unlock_log_fn log, void *log_ctx);
    /* Write all bytes to the device. 0 ok, -1 error. Any platform
     * flush after a successful write is best-effort only: sprdvcom
     * answers FlushFileBuffers with ERROR_INVALID_FUNCTION
     * (2026-12-31 rehearsal cycle 1: every sync write "failed"
     * instantly, exit 4, although the bytes had been written), so a
     * flush failure must never fail the write — report it through
     * take_note instead. */
    int (*write)(void *ctx, const uint8_t *buf, size_t len, int timeout_ms);
    /* Read up to len. >0 bytes, 0 timeout, -1 error. */
    int (*read)(void *ctx, uint8_t *buf, size_t len, int timeout_ms);
    /* Idempotent; the transport stays reusable for a reopen. */
    void (*close)(void *ctx);
    /* Platform error code of the last failed operation (Win32
     * GetLastError / libusb status), 0 if none. Optional: may be
     * NULL. For log lines only. */
    long (*last_error)(void *ctx);
    /* Name of the platform call that produced last_error (e.g.
     * "WriteFile", "SetCommTimeouts"), so a log line distinguishes
     * which call failed instead of carrying a bare code. Optional:
     * may be NULL; NULL return means unknown. For log lines only. */
    const char *(*last_op)(void *ctx);
    /* Copy out and clear a pending best-effort note (e.g. an ignored
     * FlushFileBuffers failure). Returns 1 if a note was pending.
     * Optional: may be NULL. For log lines only. */
    int (*take_note)(void *ctx, char *buf, size_t buf_len);
};

/* The platform transport (Windows serial / Unix libusb). */
struct transport *transport_platform(void);
void transport_platform_free(struct transport *t);

/* Checksums (exposed for tests). */
uint16_t unlock_crc16_xmodem(const uint8_t *data, size_t len);
uint16_t unlock_checksum_fdl(const uint8_t *data, size_t len);

/* Frame encode: packet -> 7e escaped(packet+crc) 7e. Returns frame
 * length, or 0 if out is too small. crc16 != 0 selects BootROM CRC,
 * else the FDL additive checksum. */
size_t unlock_frame_encode(const uint8_t *packet, size_t len, int crc16,
                           uint8_t *out, size_t out_len);

/* One of the six T820 catalog ids. Download mode cannot distinguish
 * the models; this validates the selection, not the hardware. */
int unlock_device_supported(const char *id);

/* Validate a plan against the compiled-in T820 sequence. 0 ok;
 * otherwise a message in err. No device I/O. */
int unlock_plan_validate(const struct unlock_plan *plan, char *err,
                         size_t err_len);

/* Validate a probe plan: device selection + wait only. A probe must
 * carry no sequence (no exec_addr/fdl/exec), so it can never be a
 * full run with a flag added. 0 ok; otherwise a message in err. */
int unlock_probe_validate(const struct unlock_plan *plan, char *err,
                          size_t err_len);

/* Run the whole sequence over an open-or-waiting transport.
 * Payload files resolve relative to the working directory. */
enum unlock_stage unlock_run(struct transport *t,
                             const struct unlock_plan *plan,
                             unlock_log_fn log, void *log_ctx);

/* Handshake-only probe: capture exactly one download-mode device,
 * send the sync byte, require the BootROM VER to be exactly
 * "SPRD3" (else UNLOCK_ERR_IDENTITY), log the connection
 * description, VER and timing, then close. Sends nothing beyond the
 * sync byte — no START_DATA, no stub — so the device is untouched
 * and can boot stock afterwards. Capture rehearsal for the test
 * plan (installer/docs/unlock-test-plan.md section 1.5). */
enum unlock_stage unlock_probe(struct transport *t,
                               const struct unlock_plan *plan,
                               unlock_log_fn log, void *log_ctx);

#endif
