/* Shared core: BSL framing, checksums, and the T820 unlock sequence.
 * Written from public protocol documentation; see
 * installer/docs/native-unlock-tool.md section 5 for the source basis.
 */
#include "unlock.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

uint64_t unlock_now_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

/* --- capture gate (shared absent->present + settle policy) -------- */

void unlock_capture_gate_init(struct unlock_capture_gate *gate, int mode) {
    memset(gate, 0, sizeof(*gate));
    gate->mode = mode;
}

enum unlock_gate_decision unlock_capture_gate_observe(
    struct unlock_capture_gate *gate, int present, const char *candidate,
    uint64_t now_ms, int *events_out) {
    int events = 0;
    enum unlock_gate_decision decision;
    if (!gate->armed) {
        gate->armed = 1;
        if (gate->mode == UNLOCK_CAPTURE_FRESH && present) {
            /* Already plugged in when capture armed: that BootROM
             * window may be stale (entered before we were listening)
             * and stale windows don't answer. Require an unplug and
             * a fresh plug-in instead of capturing it. */
            gate->need_absent = 1;
            events |= UNLOCK_GATE_EVENT_PRESENT_AT_ARM;
        }
    }
    if (!present) {
        if (gate->need_absent) {
            gate->need_absent = 0;
            events |= UNLOCK_GATE_EVENT_BECAME_ABSENT;
        }
        gate->candidate[0] = '\0';
        decision = UNLOCK_GATE_WAIT_PRESENT;
    } else if (gate->need_absent) {
        gate->candidate[0] = '\0';
        decision = UNLOCK_GATE_WAIT_ABSENT;
    } else if (!candidate || !candidate[0]) {
        /* Present but not openable (another driver): not a candidate,
         * and any earlier candidate identity no longer holds. */
        gate->candidate[0] = '\0';
        decision = UNLOCK_GATE_WAIT_PRESENT;
    } else if (strcmp(gate->candidate, candidate) != 0) {
        events |= gate->candidate[0] ? UNLOCK_GATE_EVENT_IDENTITY_CHANGED
                                     : UNLOCK_GATE_EVENT_FIRST_SEEN;
        snprintf(gate->candidate, sizeof(gate->candidate), "%s", candidate);
        gate->candidate_since_ms = now_ms;
        decision = UNLOCK_GATE_WAIT_SETTLE;
    } else if (now_ms - gate->candidate_since_ms >= UNLOCK_SETTLE_MS) {
        events |= UNLOCK_GATE_EVENT_SETTLED;
        decision = UNLOCK_GATE_OPEN_NOW;
    } else {
        decision = UNLOCK_GATE_WAIT_SETTLE;
    }
    if (events_out)
        *events_out = events;
    return decision;
}

const struct t820_payload t820_payloads[T820_FDL_COUNT] = {
    {"fdl1-boot.bin", 0x65000800u},
    {"fdl2-cboot.bin", 0xb4fffe00u},
    {"trustos_a.bin", 0xbd05fe00u},
    {"teecfg_a.bin", 0xbd03fe00u},
    {"sml_a.bin", 0xbcfffe00u},
};

static const char *const t820_devices[] = {
    "anbernic-rg-cube",  "anbernic-rg-slide", "anbernic-rg406h",
    "anbernic-rg406v",   "anbernic-rg476h",   "anbernic-rg556",
};

int unlock_device_supported(const char *id) {
    size_t i;
    for (i = 0; i < sizeof(t820_devices) / sizeof(t820_devices[0]); i++)
        if (!strcmp(id, t820_devices[i]))
            return 1;
    return 0;
}

uint16_t unlock_crc16_xmodem(const uint8_t *data, size_t len) {
    uint16_t crc = 0;
    size_t i;
    int bit;
    for (i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (bit = 0; bit < 8; bit++)
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
    }
    return crc;
}

uint16_t unlock_checksum_fdl(const uint8_t *data, size_t len) {
    uint32_t crc = 0;
    size_t i;
    for (i = 0; i + 1 < len; i += 2)
        crc += ((uint32_t)data[i] << 8) | data[i + 1];
    if (len & 1)
        crc += data[len - 1];
    crc = (crc >> 16) + (crc & 0xffff);
    crc += crc >> 16;
    return (uint16_t)~crc;
}

size_t unlock_frame_encode(const uint8_t *packet, size_t len, int crc16,
                           uint8_t *out, size_t out_len) {
    uint16_t crc = crc16 ? unlock_crc16_xmodem(packet, len)
                         : unlock_checksum_fdl(packet, len);
    size_t o = 0, i;
    if (out_len < 2)
        return 0;
    out[o++] = 0x7e;
    for (i = 0; i < len + 2; i++) {
        uint8_t b = i < len ? packet[i]
                            : (uint8_t)(i == len ? crc >> 8 : crc & 0xff);
        if (b == 0x7e || b == 0x7d) {
            if (o + 2 >= out_len)
                return 0;
            out[o++] = 0x7d;
            out[o++] = (uint8_t)(b ^ 0x20);
        } else {
            if (o + 1 >= out_len)
                return 0;
            out[o++] = b;
        }
    }
    out[o++] = 0x7e;
    return o;
}

/* Selection checks shared by the full plan and the probe: one of
 * the six devices, confirmed by name, sane wait. */
static int validate_selection(const struct unlock_plan *plan, char *err,
                              size_t err_len) {
    if (!unlock_device_supported(plan->device)) {
        snprintf(err, err_len, "%s is not a supported T820 device",
                 plan->device);
        return -1;
    }
    if (strcmp(plan->confirm_device, plan->device)) {
        snprintf(err, err_len,
                 "--confirm-device must repeat the selected device %s "
                 "exactly (got %s); download mode cannot tell Unisoc "
                 "models apart, so the selection is confirmed by name",
                 plan->device,
                 plan->confirm_device[0] ? plan->confirm_device
                                          : "(missing)");
        return -1;
    }
    if (plan->wait_seconds < 1 || plan->wait_seconds > 1800) {
        snprintf(err, err_len, "wait must be 1..1800 seconds");
        return -1;
    }
    return 0;
}

int unlock_probe_validate(const struct unlock_plan *plan, char *err,
                          size_t err_len) {
    if (validate_selection(plan, err, err_len))
        return -1;
    if (plan->exec_addr || plan->nfdl || plan->exec) {
        snprintf(err, err_len,
                 "a probe takes no exec_addr/fdl/exec sequence; it "
                 "only captures and handshakes");
        return -1;
    }
    return 0;
}

int unlock_plan_validate(const struct unlock_plan *plan, char *err,
                         size_t err_len) {
    int i;
    if (validate_selection(plan, err, err_len))
        return -1;
    if (plan->exec_addr != T820_EXEC_ADDR) {
        snprintf(err, err_len,
                 "exec_addr 0x%08x is not the T820 address 0x%08x",
                 plan->exec_addr, T820_EXEC_ADDR);
        return -1;
    }
    if (plan->nfdl != T820_FDL_COUNT) {
        snprintf(err, err_len, "the T820 sequence loads %d payloads, not %d",
                 T820_FDL_COUNT, plan->nfdl);
        return -1;
    }
    for (i = 0; i < T820_FDL_COUNT; i++) {
        if (strcmp(plan->fdl[i].file, t820_payloads[i].file) ||
            plan->fdl[i].addr != t820_payloads[i].addr) {
            snprintf(err, err_len,
                     "payload %d must be %s at 0x%08x, not %s at 0x%08x",
                     i + 1, t820_payloads[i].file, t820_payloads[i].addr,
                     plan->fdl[i].file, plan->fdl[i].addr);
            return -1;
        }
    }
    if (!plan->exec) {
        snprintf(err, err_len, "the T820 sequence ends with exec");
        return -1;
    }
    return 0;
}

/* --- session ------------------------------------------------------- */

#define CMD_CONNECT 0x00
#define CMD_START_DATA 0x01
#define CMD_MIDST_DATA 0x02
#define CMD_END_DATA 0x03
#define CMD_EXEC_DATA 0x04
#define REP_ACK 0x80
#define REP_VER 0x81
#define REP_INCOMPATIBLE_PARTITION 0x96

#define CHUNK 4096
#define IO_TIMEOUT_MS 5000

struct session {
    struct transport *t;
    unlock_log_fn log;
    void *log_ctx;
    int crc16; /* 1 in BootROM stage, 0 once FDL1 runs */
    uint8_t rx[8192];
    size_t rx_len;
    uint64_t t0_ms;   /* monotonic start of the run/probe, for t+ logs */
    size_t rx_total;  /* bytes read over the whole session */
    int last_reply;   /* last reply code parsed, -1 none yet */
};

static void slog(struct session *s, const char *line) {
    if (s->log)
        s->log(s->log_ctx, line);
}

static uint64_t elapsed_ms(struct session *s) {
    return unlock_now_ms() - s->t0_ms;
}

static void slogf(struct session *s, const char *fmt, ...) {
    char line[640];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    slog(s, line);
}

static long transport_error(struct session *s) {
    return s->t->last_error ? s->t->last_error(s->t->ctx) : 0;
}

static const char *transport_op(struct session *s) {
    const char *op = s->t->last_op ? s->t->last_op(s->t->ctx) : NULL;
    return op && op[0] ? op : "unknown";
}

/* Log (and clear) any best-effort transport note, e.g. sprdvcom
 * refusing FlushFileBuffers after a successful write. The note is
 * evidence for the next rehearsal, never a failure. */
static void drain_transport_note(struct session *s) {
    char note[160];
    if (s->t->take_note &&
        s->t->take_note(s->t->ctx, note, sizeof(note)))
        slogf(s, "stage: transport-note %s t+%llums", note,
              (unsigned long long)elapsed_ms(s));
}

static int send_packet(struct session *s, uint16_t cmd, const uint8_t *data,
                       size_t len) {
    uint8_t *packet = malloc(len + 4);
    uint8_t *frame = malloc((len + 6) * 2 + 2);
    size_t frame_len;
    int rc;
    if (!packet || !frame) {
        free(packet);
        free(frame);
        return -1;
    }
    packet[0] = (uint8_t)(cmd >> 8);
    packet[1] = (uint8_t)cmd;
    packet[2] = (uint8_t)(len >> 8);
    packet[3] = (uint8_t)len;
    if (len)
        memcpy(packet + 4, data, len);
    frame_len = unlock_frame_encode(packet, len + 4, s->crc16, frame,
                                    (len + 6) * 2 + 2);
    rc = frame_len ? s->t->write(s->t->ctx, frame, frame_len, IO_TIMEOUT_MS)
                   : -1;
    drain_transport_note(s);
    free(packet);
    free(frame);
    return rc;
}

/* Receive one reply packet. Returns reply code, 0 on timeout, -1 on
 * transport error, -2 on a frame whose checksum doesn't verify (the
 * device sent something, but not a reply we can trust — handshake
 * treats it as no-answer and retries/reopens rather than aborting).
 * When data/data_len are given, the reply
 * payload (after the 4-byte header) is copied out NUL-terminated,
 * truncated to data_len-1; the identity check needs the VER string. */
static int recv_reply_data(struct session *s, int timeout_ms, char *data,
                           size_t data_len) {
    for (;;) {
        /* Look for a complete frame in the buffer: 7e ... 7e. */
        size_t i, start = (size_t)-1;
        for (i = 0; i < s->rx_len; i++) {
            if (s->rx[i] == 0x7e) {
                if (start == (size_t)-1) {
                    start = i;
                } else if (i > start + 1) {
                    /* Unescape start+1..i-1 into packet+crc. */
                    uint8_t buf[8192];
                    size_t o = 0, j;
                    int bad = 0;
                    for (j = start + 1; j < i; j++) {
                        uint8_t b = s->rx[j];
                        if (b == 0x7d) {
                            if (++j >= i) {
                                bad = 1;
                                break;
                            }
                            b = (uint8_t)(s->rx[j] ^ 0x20);
                        }
                        if (o >= sizeof(buf)) {
                            bad = 1;
                            break;
                        }
                        buf[o++] = b;
                    }
                    /* Consume through the closing flag either way. */
                    memmove(s->rx, s->rx + i + 1, s->rx_len - i - 1);
                    s->rx_len -= i + 1;
                    if (bad || o < 6)
                        continue; /* not a reply; keep looking */
                    {
                        uint16_t want = (uint16_t)((buf[o - 2] << 8) |
                                                   buf[o - 1]);
                        uint16_t got = s->crc16
                                           ? unlock_crc16_xmodem(buf, o - 2)
                                           : unlock_checksum_fdl(buf, o - 2);
                        if (want != got)
                            return -2;
                    }
                    if (data && data_len) {
                        /* Payload is buf[4..o-2]; declared length is
                         * buf[2..3], clamped to what arrived. */
                        size_t plen = (size_t)((buf[2] << 8) | buf[3]);
                        size_t avail = o - 6, n;
                        if (plen > avail)
                            plen = avail;
                        n = plen < data_len - 1 ? plen : data_len - 1;
                        memcpy(data, buf + 4, n);
                        data[n] = '\0';
                    }
                    s->last_reply = (buf[0] << 8) | buf[1];
                    return s->last_reply;
                } else {
                    start = i; /* empty frame / repeated flag */
                }
            }
        }
        if (s->rx_len == sizeof(s->rx))
            s->rx_len = 0; /* garbage flood; resync */
        {
            int n = s->t->read(s->t->ctx, s->rx + s->rx_len,
                               sizeof(s->rx) - s->rx_len, timeout_ms);
            if (n < 0)
                return -1;
            if (n == 0)
                return 0;
            s->rx_len += (size_t)n;
            s->rx_total += (size_t)n;
        }
    }
}

static int recv_reply(struct session *s, int timeout_ms) {
    return recv_reply_data(s, timeout_ms, NULL, 0);
}

static int cmd_expect(struct session *s, uint16_t cmd, const uint8_t *data,
                      size_t len, int expect) {
    int rep;
    if (send_packet(s, cmd, data, len))
        return -1;
    rep = recv_reply(s, IO_TIMEOUT_MS);
    return rep == expect ? 0 : -1;
}

/* Handshake with reopen: capture (or reopen) the device, send the
 * sync byte, expect VER; copies the VER payload (e.g. "SPRD3") to
 * ver. Only the sync byte is ever (re)sent here — reopening never
 * replays a stub/FDL payload, so this is safe at the initial capture
 * (probe included) and at the FDL1 re-handshake alike.
 *
 * Why reopen: a handle opened mid-enumeration can be stale — writes
 * succeed into the void and the device never answers (2026-12-31
 * probe). Retrying syncs on that same handle cannot recover; closing
 * and re-enumerating (with the transport's settle gate) can, which
 * is the cure spd_dump's flashing path already uses. A transport
 * read/write error likewise means the handle is dead, not that the
 * device refused, so it reopens instead of aborting.
 *
 * Bounded: at most HS_MAX_OPENS opens, HS_SYNCS_PER_OPEN syncs each,
 * and an overall deadline once the device has first been captured
 * (the initial plug-in wait is the caller's wait_seconds, not part
 * of the deadline). Returns 0 on VER, 1 when the first FRESH capture
 * never produced a device, -1 when captured/reopened handshakes
 * never answered. On failure the transport is closed. */
#define HS_MAX_OPENS 4
#define HS_SYNCS_PER_OPEN 3
#define HS_RECV_MS 1000
#define HS_DEADLINE_MS 60000
#define HS_REOPEN_WAIT_MAX_S 30

static int handshake_with_reopen(struct session *s, const char *label,
                                 int first_mode, int first_wait_seconds,
                                 int already_open, char *ver,
                                 size_t ver_len) {
    int open_idx;
    uint64_t deadline_ms = 0; /* set once a device is in hand */
    if (already_open || first_mode == UNLOCK_CAPTURE_REOPEN)
        deadline_ms = unlock_now_ms() + HS_DEADLINE_MS;
    for (open_idx = 0; open_idx < HS_MAX_OPENS; open_idx++) {
        char describe[160] = "";
        int mode = open_idx == 0 ? first_mode : UNLOCK_CAPTURE_REOPEN;
        int wait_seconds = first_wait_seconds;
        int sync_idx, dead_handle = 0;
        if (open_idx > 0) {
            uint64_t now = unlock_now_ms();
            long remain_s;
            if (deadline_ms && now >= deadline_ms)
                break;
            remain_s = deadline_ms
                           ? (long)((deadline_ms - now + 999) / 1000)
                           : HS_REOPEN_WAIT_MAX_S;
            if (remain_s > HS_REOPEN_WAIT_MAX_S)
                remain_s = HS_REOPEN_WAIT_MAX_S;
            if (remain_s < 1)
                remain_s = 1;
            wait_seconds = (int)remain_s;
        }
        if (already_open && open_idx == 0) {
            /* FDL1 re-handshake: try the handle FDL1 was loaded over
             * first; reopen only if it doesn't answer. */
            slogf(s, "stage: %s-open attempt=1 mode=existing t+%llums",
                  label, (unsigned long long)elapsed_ms(s));
        } else {
            slogf(s, "stage: %s-open attempt=%d mode=%s wait=%ds t+%llums",
                  label, open_idx + 1,
                  mode == UNLOCK_CAPTURE_FRESH ? "fresh" : "reopen",
                  wait_seconds, (unsigned long long)elapsed_ms(s));
            if (s->t->wait_open(s->t->ctx, wait_seconds, mode, describe,
                                sizeof(describe), s->log, s->log_ctx)) {
                slogf(s,
                      "stage: %s-open attempt=%d failed error=%ld "
                      "op=%s t+%llums",
                      label, open_idx + 1, transport_error(s),
                      transport_op(s),
                      (unsigned long long)elapsed_ms(s));
                if (open_idx == 0 && first_mode == UNLOCK_CAPTURE_FRESH)
                    return 1; /* never captured: capture stage */
                return -1;
            }
            /* describe carries the engine's connection-evidence
             * wording. */
            slog(s, describe);
        }
        if (!deadline_ms)
            deadline_ms = unlock_now_ms() + HS_DEADLINE_MS;
        s->rx_len = 0; /* nothing buffered survives a (re)open */
        for (sync_idx = 0; sync_idx < HS_SYNCS_PER_OPEN; sync_idx++) {
            uint8_t sync = 0x7e;
            size_t rx_before = s->rx_total;
            int rep;
            if (unlock_now_ms() >= deadline_ms)
                break;
            if (ver && ver_len)
                ver[0] = '\0';
            slogf(s, "stage: %s-sync open=%d sync=%d t+%llums", label,
                  open_idx + 1, sync_idx + 1,
                  (unsigned long long)elapsed_ms(s));
            if (s->t->write(s->t->ctx, &sync, 1, IO_TIMEOUT_MS)) {
                drain_transport_note(s);
                slogf(s,
                      "stage: %s-sync open=%d sync=%d write-error=%ld "
                      "op=%s t+%llums",
                      label, open_idx + 1, sync_idx + 1,
                      transport_error(s), transport_op(s),
                      (unsigned long long)elapsed_ms(s));
                dead_handle = 1;
                break;
            }
            drain_transport_note(s);
            rep = recv_reply_data(s, HS_RECV_MS, ver, ver_len);
            if (rep == REP_VER) {
                slogf(s,
                      "stage: %s-sync open=%d sync=%d reply=0x%04x "
                      "rx=%zu t+%llums",
                      label, open_idx + 1, sync_idx + 1, rep,
                      s->rx_total - rx_before,
                      (unsigned long long)elapsed_ms(s));
                return 0;
            }
            if (rep == 0)
                slogf(s,
                      "stage: %s-sync open=%d sync=%d timeout rx=%zu "
                      "t+%llums",
                      label, open_idx + 1, sync_idx + 1,
                      s->rx_total - rx_before,
                      (unsigned long long)elapsed_ms(s));
            else if (rep == -2)
                slogf(s,
                      "stage: %s-sync open=%d sync=%d bad-frame rx=%zu "
                      "t+%llums",
                      label, open_idx + 1, sync_idx + 1,
                      s->rx_total - rx_before,
                      (unsigned long long)elapsed_ms(s));
            else if (rep < 0) {
                slogf(s,
                      "stage: %s-sync open=%d sync=%d read-error=%ld "
                      "op=%s rx=%zu t+%llums",
                      label, open_idx + 1, sync_idx + 1,
                      transport_error(s), transport_op(s),
                      s->rx_total - rx_before,
                      (unsigned long long)elapsed_ms(s));
                dead_handle = 1;
                break;
            } else
                slogf(s,
                      "stage: %s-sync open=%d sync=%d reply=0x%04x "
                      "(not VER) rx=%zu t+%llums",
                      label, open_idx + 1, sync_idx + 1, rep,
                      s->rx_total - rx_before,
                      (unsigned long long)elapsed_ms(s));
        }
        s->t->close(s->t->ctx);
        if (open_idx + 1 < HS_MAX_OPENS &&
            unlock_now_ms() < deadline_ms)
            slogf(s,
                  "stage: %s-reopen after open=%d (%s); fresh "
                  "enumeration, settle, reopen t+%llums",
                  label, open_idx + 1,
                  dead_handle ? "transport error" : "no answer",
                  (unsigned long long)elapsed_ms(s));
    }
    return -1;
}

/* Make a device-supplied string safe to log: printable ASCII only. */
static void sanitize(char *str) {
    for (; *str; str++)
        if (*str < 0x20 || *str > 0x7e)
            *str = '?';
}

static uint8_t *read_file(const char *path, size_t *len_out) {
    FILE *f = fopen(path, "rb");
    uint8_t *buf;
    long len;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) {
        fclose(f);
        return NULL;
    }
    buf = malloc((size_t)len);
    if (!buf || fread(buf, 1, (size_t)len, f) != (size_t)len) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *len_out = (size_t)len;
    return buf;
}

/* START_DATA(addr,len) / MIDST_DATA chunks / END_DATA, each ACKed. */
static int send_file(struct session *s, const char *path, uint32_t addr) {
    size_t len, off;
    uint8_t *buf = read_file(path, &len);
    uint8_t hdr[8];
    char line[128];
    if (!buf)
        return -2;
    hdr[0] = (uint8_t)(addr >> 24);
    hdr[1] = (uint8_t)(addr >> 16);
    hdr[2] = (uint8_t)(addr >> 8);
    hdr[3] = (uint8_t)addr;
    hdr[4] = (uint8_t)(len >> 24);
    hdr[5] = (uint8_t)(len >> 16);
    hdr[6] = (uint8_t)(len >> 8);
    hdr[7] = (uint8_t)len;
    if (cmd_expect(s, CMD_START_DATA, hdr, 8, REP_ACK)) {
        free(buf);
        return -1;
    }
    for (off = 0; off < len; off += CHUNK) {
        size_t n = len - off > CHUNK ? CHUNK : len - off;
        if (cmd_expect(s, CMD_MIDST_DATA, buf + off, n, REP_ACK)) {
            free(buf);
            return -1;
        }
    }
    free(buf);
    if (cmd_expect(s, CMD_END_DATA, NULL, 0, REP_ACK))
        return -1;
    snprintf(line, sizeof(line), "fdl loaded: %s", path);
    slog(s, line);
    return 0;
}

/* Capture + handshake + pre-stub identity check, shared verbatim by
 * the full run and the probe so rehearsal exercises exactly the
 * gates the run does. On UNLOCK_OK the session is connected and the
 * BootROM answered "SPRD3"; nothing beyond the sync byte was sent.
 * On any other stage the transport is already closed. Logs the
 * connection description (descriptors on libusb, COM port on
 * Windows) and capture/handshake timing. The first capture is
 * FRESH (a device already present at arm time is ignored until it
 * is unplugged and replugged — stale BootROM windows don't answer);
 * unanswered syncs reopen with fresh enumeration + settle instead
 * of retrying a possibly stale handle (handshake_with_reopen). */
static enum unlock_stage capture_identity(struct session *s,
                                          const struct unlock_plan *plan) {
    char line[512];
    uint64_t capture_t0 = unlock_now_ms();
    int rc;
    slogf(s, "stage: capture wait=%ds t+%llums", plan->wait_seconds,
          (unsigned long long)elapsed_ms(s));
    slog(s, "stage: handshake");
    {
        char ver[128] = "";
        rc = handshake_with_reopen(s, "handshake", UNLOCK_CAPTURE_FRESH,
                                   plan->wait_seconds, 0, ver,
                                   sizeof(ver));
        if (rc == 1) {
            slog(s, "error: capture: download-mode device did not appear");
            return UNLOCK_ERR_CAPTURE;
        }
        /* Legacy whole-second timing lines (test-plan evidence). */
        snprintf(line, sizeof(line), "stage: capture-seconds %llu",
                 (unsigned long long)((unlock_now_ms() - capture_t0) /
                                      1000));
        slog(s, line);
        if (rc != 0) {
            slog(s,
                 "error: handshake: BootROM did not answer with its version");
            return UNLOCK_ERR_HANDSHAKE;
        }
        /* Pre-stub identity check, and its honest limit. The BootROM
         * VER payload is the generic string "SPRD3" on every Unisoc
         * chip family checked in public logs (ums9620/T820, ums9230,
         * ums9117, sc9863a): it proves a Unisoc BootROM answered, not
         * which chip it is, and the USB id 1782:4d00 is likewise
         * shared. No pre-stub chip identifier is known to exist (a
         * CHIP ID only appears once custom FDL1 code runs, which is
         * after the stub). So: anything but exactly "SPRD3" aborts
         * here, before the stub — "SPRD4:AutoD" is the uboot
         * autodloader, not the BootROM, and an empty/other reply is
         * not a device this sequence may touch. A matching "SPRD3"
         * still cannot distinguish a T820 from an incompatible Unisoc
         * device plugged in by mistake; that residual risk is carried
         * by the confirmed selection (--confirm-device, the app's
         * model checkbox), stated in the log line below rather than
         * silently proceeded past. */
        sanitize(ver);
        snprintf(line, sizeof(line),
                 "stage: identity bootrom_ver=\"%s\" selected=%s", ver,
                 plan->device);
        slog(s, line);
        if (strcmp(ver, "SPRD3")) {
            snprintf(line, sizeof(line),
                     "error: identity: connected device answered \"%s\", "
                     "not the Unisoc BootROM version \"SPRD3\"; refusing "
                     "to send the unlock stub to unidentified hardware; "
                     "nothing was erased",
                     ver[0] ? ver : "(empty)");
            slog(s, line);
            s->t->close(s->t->ctx);
            return UNLOCK_ERR_IDENTITY;
        }
        snprintf(line, sizeof(line),
                 "stage: identity-warning: download mode cannot tell a "
                 "T820 from other Unisoc chips; accepted only because "
                 "%s was explicitly confirmed as the connected device",
                 plan->device);
        slog(s, line);
    }
    snprintf(line, sizeof(line), "stage: handshake-seconds %llu",
             (unsigned long long)((unlock_now_ms() - capture_t0) / 1000));
    slog(s, line);
    return UNLOCK_OK;
}

enum unlock_stage unlock_probe(struct transport *t,
                               const struct unlock_plan *plan,
                               unlock_log_fn log, void *log_ctx) {
    struct session s;
    enum unlock_stage stage;
    memset(&s, 0, sizeof(s));
    s.t = t;
    s.log = log;
    s.log_ctx = log_ctx;
    s.crc16 = 1;
    s.t0_ms = unlock_now_ms();
    s.last_reply = -1;
    slog(&s, "stage: probe (handshake only; nothing will be sent "
             "beyond the sync byte)");
    stage = capture_identity(&s, plan);
    if (stage != UNLOCK_OK)
        return stage;
    slog(&s, "stage: probe-ok (device untouched; exit download mode "
             "and boot stock to confirm)");
    t->close(t->ctx);
    return UNLOCK_OK;
}

enum unlock_stage unlock_run(struct transport *t,
                             const struct unlock_plan *plan,
                             unlock_log_fn log, void *log_ctx) {
    struct session s;
    char line[256];
    int i, rc;
    enum unlock_stage stage;
    memset(&s, 0, sizeof(s));
    s.t = t;
    s.log = log;
    s.log_ctx = log_ctx;
    s.crc16 = 1;
    s.t0_ms = unlock_now_ms();
    s.last_reply = -1;

    stage = capture_identity(&s, plan);
    if (stage != UNLOCK_OK)
        return stage;

    /* Exec stub: load at the exec address and run it. The stub rewrites
     * the BootROM verify path; whether it ACKs the exec is unconfirmed
     * until a device run, so ACK or silence both proceed and any other
     * reply fails the stage. */
    slog(&s, "stage: stub");
    rc = send_file(&s, T820_STUB_FILE, plan->exec_addr);
    if (rc == -2) {
        snprintf(line, sizeof(line), "error: stub: cannot read %s",
                 T820_STUB_FILE);
        slog(&s, line);
        t->close(t->ctx);
        return UNLOCK_ERR_FILE;
    }
    if (rc || send_packet(&s, CMD_EXEC_DATA, NULL, 0)) {
        slog(&s, "error: stub: exec stub was not accepted");
        t->close(t->ctx);
        return UNLOCK_ERR_STUB;
    }
    {
        int rep = recv_reply(&s, 2000);
        if (rep != 0 && rep != REP_ACK) {
            snprintf(line, sizeof(line),
                     "error: stub: unexpected reply 0x%04x", rep);
            slog(&s, line);
            t->close(t->ctx);
            return UNLOCK_ERR_STUB;
        }
    }

    /* FDL1, then the checksum switches and FDL1 re-handshakes. */
    slog(&s, "stage: fdl1");
    rc = send_file(&s, plan->fdl[0].file, plan->fdl[0].addr);
    if (rc == -2) {
        snprintf(line, sizeof(line), "error: fdl1: cannot read %s",
                 plan->fdl[0].file);
        slog(&s, line);
        t->close(t->ctx);
        return UNLOCK_ERR_FILE;
    }
    if (rc || cmd_expect(&s, CMD_EXEC_DATA, NULL, 0, REP_ACK)) {
        slog(&s, "error: fdl1: FDL1 was not accepted or did not start");
        t->close(t->ctx);
        return UNLOCK_ERR_FDL1;
    }
    s.crc16 = 0;
    s.rx_len = 0;
    {
        /* FDL1 re-enumerates the USB device as it starts, so the
         * handle FDL1 was loaded over may be stale exactly like a
         * mid-enumeration capture. Close it and reopen with fresh
         * enumeration + settle (REOPEN mode: the device is
         * legitimately already present; no replug is asked for).
         * Only the sync byte is resent — never the stub or FDL1. */
        char ver[128] = "";
        if (handshake_with_reopen(&s, "fdl1-handshake",
                                  UNLOCK_CAPTURE_REOPEN,
                                  HS_REOPEN_WAIT_MAX_S, 1, ver,
                                  sizeof(ver))) {
            slog(&s, "error: fdl1: FDL1 did not answer with its version");
            return UNLOCK_ERR_FDL1;
        }
        sanitize(ver);
        snprintf(line, sizeof(line), "stage: fdl1-ver \"%s\"", ver);
        slog(&s, line);
    }

    slog(&s, "stage: payload");
    for (i = 1; i < plan->nfdl; i++) {
        rc = send_file(&s, plan->fdl[i].file, plan->fdl[i].addr);
        if (rc) {
            snprintf(line, sizeof(line), "error: payload: %s %s",
                     plan->fdl[i].file,
                     rc == -2 ? "cannot be read" : "was not accepted");
            slog(&s, line);
            t->close(t->ctx);
            return rc == -2 ? UNLOCK_ERR_FILE : UNLOCK_ERR_PAYLOAD;
        }
    }

    slog(&s, "stage: exec");
    if (send_packet(&s, CMD_EXEC_DATA, NULL, 0)) {
        slog(&s, "error: exec: final exec could not be sent");
        t->close(t->ctx);
        return UNLOCK_ERR_EXEC;
    }
    {
        int rep = recv_reply(&s, IO_TIMEOUT_MS);
        if (rep != REP_ACK && rep != REP_INCOMPATIBLE_PARTITION) {
            snprintf(line, sizeof(line),
                     "error: exec: unexpected reply 0x%04x", rep);
            slog(&s, line);
            t->close(t->ctx);
            return UNLOCK_ERR_EXEC;
        }
    }
    slog(&s, "stage: done");
    t->close(t->ctx);
    return UNLOCK_OK;
}
