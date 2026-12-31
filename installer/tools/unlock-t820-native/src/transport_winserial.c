/* Windows transport: plain Win32 serial over the sprdvcom COM port —
 * the same driver flashing uses, no WinUSB swap, no Channel9.dll.
 * The engine's driver-fix step runs before launch; if the only
 * download-mode binding is WinUSB this refuses instead of opening it.
 *
 * Capture reliability (2026-12-31): opening the COM port on the
 * first scan that sees sprdvcom can land mid-enumeration, while PnP
 * is still rebinding the port; writes then go into a stale handle
 * and the BootROM never answers. So capture goes through the shared
 * capture gate: FRESH mode ignores a device already present at arm
 * time until it is unplugged and replugged (stale BootROM windows
 * don't answer), and every open waits for the same device instance
 * + port + service to be stable across scans spanning
 * UNLOCK_SETTLE_MS. Reopens re-enumerate from scratch — a remembered
 * COM name is never trusted.
 */
#ifdef _WIN32
#include "unlock.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <setupapi.h>

struct win_ctx {
    HANDLE port;
    long last_error;
    const char *last_op; /* Win32 call that produced last_error */
    char note[160];      /* pending best-effort note, or empty */
    int flush_noted;     /* flush-failure note already queued this open */
};

/* Record a failed Win32 call: code plus which call, so log lines
 * distinguish e.g. SetCommTimeouts from WriteFile (2026-12-31
 * rehearsal cycle 1 logged only write-error=1). */
static int win_fail(struct win_ctx *c, const char *op) {
    c->last_error = (long)GetLastError();
    c->last_op = op;
    return -1;
}

static void wlog(unlock_log_fn log, void *log_ctx, const char *fmt, ...) {
    char line[768];
    va_list ap;
    if (!log)
        return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log(log_ctx, line);
}

static int contains_ci(const char *hay, const char *needle) {
    size_t n = strlen(needle), i;
    if (!hay)
        return 0;
    for (; *hay; hay++) {
        for (i = 0; i < n; i++)
            if (!hay[i] ||
                tolower((unsigned char)hay[i]) !=
                    tolower((unsigned char)needle[i]))
                break;
        if (i == n)
            return 1;
    }
    return 0;
}

struct scan_result {
    int present;     /* any 1782:4d00 node at all */
    int other_driver; /* a node not on sprdvcom (incl. composite parent) */
    int matches;     /* sprdvcom nodes with a PortName */
    char port[64];
    char instance[512];
    char service[256];
};

/* One scan for 1782:4d00 nodes. Every class is scanned, not just
 * Ports: a WinUSB-bound download-mode device is in the USBDevice
 * class, and scanning Ports alone made "present on another driver"
 * unreachable for exactly the binding this must refuse. A sprdvcom
 * match wins over another-driver nodes in the same scan (a composite
 * parent on usbccgp beside its sprdvcom interface is one usable
 * device, not a conflict). */
static void scan_once(struct scan_result *r) {
    HDEVINFO set;
    SP_DEVINFO_DATA info;
    DWORD idx;
    memset(r, 0, sizeof(*r));
    set = SetupDiGetClassDevsA(NULL, "USB", NULL,
                               DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE)
        return;
    info.cbSize = sizeof(info);
    for (idx = 0; SetupDiEnumDeviceInfo(set, idx, &info); idx++) {
        char hwids[1024] = "", service[256] = "";
        if (!SetupDiGetDeviceRegistryPropertyA(
                set, &info, SPDRP_HARDWAREID, NULL, (PBYTE)hwids,
                sizeof(hwids), NULL))
            continue;
        if (!contains_ci(hwids, "VID_1782&PID_4D00"))
            continue;
        r->present = 1;
        SetupDiGetDeviceRegistryPropertyA(set, &info, SPDRP_SERVICE, NULL,
                                          (PBYTE)service, sizeof(service),
                                          NULL);
        if (!r->instance[0]) {
            /* First present node, whatever its driver: evidence for
             * the present-at-arm log line. */
            DWORD need = 0;
            if (!SetupDiGetDeviceInstanceIdA(set, &info, r->instance,
                                             sizeof(r->instance), &need))
                r->instance[0] = '\0';
            if (!r->service[0])
                snprintf(r->service, sizeof(r->service), "%s", service);
        }
        if (!contains_ci(service, "sprdvcom")) {
            r->other_driver = 1;
            continue;
        }
        {
            char port[64] = "";
            HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL,
                                            0, DIREG_DEV, KEY_READ);
            if (key != INVALID_HANDLE_VALUE) {
                DWORD len = sizeof(port), type = 0;
                if (RegQueryValueExA(key, "PortName", NULL, &type,
                                     (LPBYTE)port, &len) !=
                        ERROR_SUCCESS ||
                    type != REG_SZ)
                    port[0] = '\0';
                RegCloseKey(key);
            }
            if (!port[0])
                continue; /* sprdvcom node without a port yet: settling */
            r->matches++;
            if (r->matches == 1) {
                DWORD need = 0;
                snprintf(r->port, sizeof(r->port), "%s", port);
                snprintf(r->service, sizeof(r->service), "%s", service);
                if (!SetupDiGetDeviceInstanceIdA(set, &info, r->instance,
                                                 sizeof(r->instance),
                                                 &need))
                    snprintf(r->instance, sizeof(r->instance),
                             "(instance unknown, error %lu)",
                             (unsigned long)GetLastError());
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}

/* Configure a freshly opened port. Every step is checked: a port we
 * could not configure is not a capture, it is a retry. Returns 0 ok,
 * -1 with ctx->last_error set (caller closes and keeps waiting). */
static int configure_port(struct win_ctx *c) {
    DCB dcb;
    COMMTIMEOUTS timeouts;
    memset(&dcb, 0, sizeof(dcb));
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(c->port, &dcb))
        return win_fail(c, "GetCommState");
    dcb.BaudRate = CBR_115200;
    dcb.ByteSize = 8;
    dcb.Parity = NOPARITY;
    dcb.StopBits = ONESTOPBIT;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fNull = FALSE;
    dcb.fAbortOnError = FALSE;
    if (!SetCommState(c->port, &dcb))
        return win_fail(c, "SetCommState");
    memset(&timeouts, 0, sizeof(timeouts));
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant = 1000;
    timeouts.WriteTotalTimeoutMultiplier = 1;
    timeouts.WriteTotalTimeoutConstant = 5000;
    if (!SetCommTimeouts(c->port, &timeouts))
        return win_fail(c, "SetCommTimeouts");
    /* Drop anything the driver buffered before we owned the port, so
     * the handshake reads the BootROM's reply, not stale bytes. */
    if (!PurgeComm(c->port, PURGE_TXABORT | PURGE_RXABORT |
                               PURGE_TXCLEAR | PURGE_RXCLEAR))
        return win_fail(c, "PurgeComm");
    return 0;
}

#define POLL_MS 100
#define OPEN_RETRY_MS 500

static int win_wait_open(void *vctx, int wait_seconds, int mode,
                         char *describe, size_t describe_len,
                         unlock_log_fn log, void *log_ctx) {
    struct win_ctx *c = vctx;
    struct unlock_capture_gate gate;
    uint64_t arm_ms = unlock_now_ms();
    uint64_t deadline_ms = arm_ms + (uint64_t)wait_seconds * 1000u;
    uint64_t other_since_ms = 0, last_open_try_ms = 0;
    int reported_other = 0;
    char reported_busy[64] = "";
    long reported_open_error = 0;
    unlock_capture_gate_init(&gate, mode);
    c->last_error = 0;
    c->last_op = NULL;
    c->note[0] = '\0';
    c->flush_noted = 0;
    wlog(log, log_ctx, "stage: capture-arm mode=%s wait=%ds t+0ms",
         mode == UNLOCK_CAPTURE_FRESH ? "fresh" : "reopen", wait_seconds);
    for (;;) {
        struct scan_result scan;
        char candidate[640] = "";
        int events = 0;
        enum unlock_gate_decision decision;
        uint64_t now = unlock_now_ms();
        scan_once(&scan);
        if (scan.matches > 1) {
            /* They share the USB id and can't be told apart, so
             * unlocking must refuse rather than open the first. */
            wlog(log, log_ctx,
                 "error: capture: more than one download-mode device; "
                 "unplug the others");
            return -1;
        }
        if (scan.matches == 1)
            snprintf(candidate, sizeof(candidate), "%s|%s|%s",
                     scan.instance, scan.port, scan.service);
        decision = unlock_capture_gate_observe(
            &gate, scan.present, candidate[0] ? candidate : NULL, now,
            &events);
        if (events & UNLOCK_GATE_EVENT_PRESENT_AT_ARM)
            wlog(log, log_ctx,
                 "stage: capture-present-at-arm instance=%s port=%s "
                 "service=%s t+%llums; a device already connected when "
                 "capture armed may be in a stale download-mode window "
                 "that will not answer: unplug it, then plug it in "
                 "again holding Home/Back",
                 scan.instance[0] ? scan.instance : "(unknown)",
                 scan.port[0] ? scan.port : "(none)",
                 scan.service[0] ? scan.service : "(other driver)",
                 (unsigned long long)(now - arm_ms));
        if (events & UNLOCK_GATE_EVENT_BECAME_ABSENT)
            wlog(log, log_ctx,
                 "stage: capture-absent t+%llums; waiting for a fresh "
                 "plug-in",
                 (unsigned long long)(now - arm_ms));
        if (events & (UNLOCK_GATE_EVENT_FIRST_SEEN |
                      UNLOCK_GATE_EVENT_IDENTITY_CHANGED))
            wlog(log, log_ctx,
                 "stage: capture-first-seen instance=%s port=%s "
                 "service=%s t+%llums; settling %dms before open",
                 scan.instance, scan.port, scan.service,
                 (unsigned long long)(now - arm_ms), UNLOCK_SETTLE_MS);
        if (decision == UNLOCK_GATE_OPEN_NOW &&
            now - last_open_try_ms >=
                (last_open_try_ms ? OPEN_RETRY_MS : 0)) {
            char path[80];
            last_open_try_ms = now;
            snprintf(path, sizeof(path), "\\\\.\\%s", scan.port);
            c->port = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0,
                                  NULL, OPEN_EXISTING, 0, NULL);
            if (c->port == INVALID_HANDLE_VALUE) {
                DWORD err = GetLastError();
                c->port = NULL;
                c->last_error = (long)err;
                c->last_op = "CreateFile";
                /* The exclusive open was refused. Another program
                 * holding the port (a Unisoc tool, a serial terminal,
                 * Windows probing the new COM port) is often
                 * transient, so keep retrying until the wait runs out
                 * — but say so once per port, in the wording the
                 * engine classifies, instead of waiting silently and
                 * reporting a missing device. */
                if ((err == ERROR_ACCESS_DENIED ||
                     err == ERROR_SHARING_VIOLATION) &&
                    strcmp(reported_busy, scan.port) != 0) {
                    snprintf(reported_busy, sizeof(reported_busy), "%s",
                             scan.port);
                    wlog(log, log_ctx,
                         "serial port %s is in use by another program",
                         scan.port);
                } else if (reported_open_error != (long)err) {
                    reported_open_error = (long)err;
                    wlog(log, log_ctx,
                         "stage: capture-open-failed port=%s error=%lu "
                         "t+%llums; retrying",
                         scan.port, (unsigned long)err,
                         (unsigned long long)(now - arm_ms));
                }
            } else if (configure_port(c)) {
                wlog(log, log_ctx,
                     "stage: capture-open-failed port=%s "
                     "configure-error=%ld op=%s t+%llums; retrying",
                     scan.port, c->last_error,
                     c->last_op ? c->last_op : "unknown",
                     (unsigned long long)(now - arm_ms));
                CloseHandle(c->port);
                c->port = NULL;
            } else {
                wlog(log, log_ctx,
                     "stage: capture-open instance=%s port=%s "
                     "service=%s settled-ms=%llu t+%llums",
                     scan.instance, scan.port, scan.service,
                     (unsigned long long)(now -
                                          gate.candidate_since_ms),
                     (unsigned long long)(now - arm_ms));
                snprintf(describe, describe_len,
                         "connected through Unisoc's driver (%s)",
                         scan.port);
                c->last_error = 0;
                c->last_op = NULL;
                c->flush_noted = 0;
                return 0;
            }
        }
        if (scan.present && scan.matches == 0 && scan.other_driver &&
            decision != UNLOCK_GATE_WAIT_ABSENT) {
            /* Only once it lasts: mid-enumeration the device can show
             * on a parent/other binding for a moment before sprdvcom
             * binds its interface. */
            if (!other_since_ms)
                other_since_ms = now;
            if (now - other_since_ms >= 5000 && !reported_other) {
                reported_other = 1;
                wlog(log, log_ctx,
                     "error: capture: download mode uses another "
                     "driver, not Unisoc's (SPRD U2S Diag); run the "
                     "installer's driver fix first");
            }
        } else {
            other_since_ms = 0;
        }
        if (!scan.present) {
            reported_busy[0] = '\0';
            reported_open_error = 0;
            reported_other = 0;
        }
        /* A candidate first seen just before the deadline still gets
         * its settle window + open attempt (2 s grace), so a plug-in
         * at the last moment isn't failed by the settle itself. */
        if (unlock_now_ms() >= deadline_ms &&
            !((decision == UNLOCK_GATE_WAIT_SETTLE ||
               decision == UNLOCK_GATE_OPEN_NOW) &&
              unlock_now_ms() < deadline_ms + 2000)) {
            wlog(log, log_ctx,
                 "stage: capture-timeout mode=%s waited-ms=%llu",
                 mode == UNLOCK_CAPTURE_FRESH ? "fresh" : "reopen",
                 (unsigned long long)(unlock_now_ms() - arm_ms));
            return -1;
        }
        Sleep(POLL_MS);
    }
}

static int win_write(void *vctx, const uint8_t *buf, size_t len,
                     int timeout_ms) {
    struct win_ctx *c = vctx;
    size_t off = 0;
    COMMTIMEOUTS timeouts;
    if (!c->port || c->port == INVALID_HANDLE_VALUE) {
        c->last_error = ERROR_INVALID_HANDLE;
        c->last_op = "WriteFile";
        return -1;
    }
    /* Honor the caller's timeout as far as Win32 allows: a per-byte
     * multiplier plus the caller's budget as the constant. The read
     * fields are written with the same values configure_port and
     * win_read use, so no GetCommTimeouts round-trip is needed (one
     * fewer driver call that could refuse). SetCommTimeouts itself
     * is proven accepted by sprdvcom: configure_port already ran it
     * before this open was handed out. */
    memset(&timeouts, 0, sizeof(timeouts));
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant = 1000;
    timeouts.WriteTotalTimeoutMultiplier = 1;
    timeouts.WriteTotalTimeoutConstant =
        timeout_ms > 0 ? (DWORD)timeout_ms : 5000;
    if (!SetCommTimeouts(c->port, &timeouts))
        return win_fail(c, "SetCommTimeouts");
    while (off < len) {
        DWORD done = 0;
        if (!WriteFile(c->port, buf + off, (DWORD)(len - off), &done,
                       NULL)) {
            return win_fail(c, "WriteFile");
        }
        if (done == 0) {
            /* Success with zero bytes: GetLastError is meaningless
             * here, so name the failure ourselves. */
            c->last_error = ERROR_WRITE_FAULT;
            c->last_op = "WriteFile";
            return -1;
        }
        off += done;
    }
    /* Best-effort flush only. sprdvcom answers FlushFileBuffers
     * with ERROR_INVALID_FUNCTION (2026-12-31 rehearsal cycle 1:
     * captured COM17, settled, opened, then every sync "failed"
     * instantly with write-error=1 although WriteFile had taken the
     * byte; the pre-flush build got silence instead, and
     * spd_dump's working flashing path never flushes). The bytes
     * are already the driver's; a refused flush must not fail the
     * write. Note the first refusal per open as evidence. */
    if (!FlushFileBuffers(c->port) && !c->flush_noted) {
        c->flush_noted = 1;
        snprintf(c->note, sizeof(c->note),
                 "FlushFileBuffers refused error=%lu after successful "
                 "WriteFile; ignored (best-effort)",
                 (unsigned long)GetLastError());
    }
    c->last_error = 0;
    c->last_op = NULL;
    return 0;
}

static int win_read(void *vctx, uint8_t *buf, size_t len, int timeout_ms) {
    struct win_ctx *c = vctx;
    DWORD done = 0;
    COMMTIMEOUTS timeouts;
    if (!c->port || c->port == INVALID_HANDLE_VALUE) {
        c->last_error = ERROR_INVALID_HANDLE;
        c->last_op = "ReadFile";
        return -1;
    }
    /* Same full-struct timeouts as win_write (see there): no
     * GetCommTimeouts round-trip. */
    memset(&timeouts, 0, sizeof(timeouts));
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.ReadTotalTimeoutConstant =
        timeout_ms > 0 ? (DWORD)timeout_ms : 1000;
    timeouts.WriteTotalTimeoutMultiplier = 1;
    timeouts.WriteTotalTimeoutConstant = 5000;
    if (!SetCommTimeouts(c->port, &timeouts))
        return win_fail(c, "SetCommTimeouts");
    if (!ReadFile(c->port, buf, (DWORD)len, &done, NULL))
        return win_fail(c, "ReadFile");
    if (done > 0) {
        c->last_error = 0;
        c->last_op = NULL;
    }
    return (int)done;
}

static void win_close(void *vctx) {
    struct win_ctx *c = vctx;
    if (c->port && c->port != INVALID_HANDLE_VALUE)
        CloseHandle(c->port);
    c->port = NULL;
}

static long win_last_error(void *vctx) {
    return ((struct win_ctx *)vctx)->last_error;
}

static const char *win_last_op(void *vctx) {
    return ((struct win_ctx *)vctx)->last_op;
}

static int win_take_note(void *vctx, char *buf, size_t buf_len) {
    struct win_ctx *c = vctx;
    if (!c->note[0] || !buf_len)
        return 0;
    snprintf(buf, buf_len, "%s", c->note);
    c->note[0] = '\0';
    return 1;
}

struct transport *transport_platform(void) {
    struct transport *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->ctx = calloc(1, sizeof(struct win_ctx));
    if (!t->ctx) {
        free(t);
        return NULL;
    }
    t->wait_open = win_wait_open;
    t->write = win_write;
    t->read = win_read;
    t->close = win_close;
    t->last_error = win_last_error;
    t->last_op = win_last_op;
    t->take_note = win_take_note;
    return t;
}

void transport_platform_free(struct transport *t) {
    if (!t)
        return;
    free(t->ctx);
    free(t);
}
#endif /* _WIN32 */
