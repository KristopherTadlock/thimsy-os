/* Mock-transport tests: a scripted T820 BootROM/FDL1 that ACKs the
 * sequence, plus failure staging. No hardware.
 */
#include "../src/unlock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#else
#include <unistd.h>
#endif

static int failures;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            printf("FAIL: %s\n", msg);                                         \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* --- scripted device ------------------------------------------------ */

struct mock {
    uint8_t rx[65536]; /* replies waiting for the tool */
    size_t rx_len;
    int crc16;         /* checksum mode for replies */
    uint32_t last_start_addr;
    int execs;
    int fail_stub;     /* reply 0x84 to the stub load */
    int fail_capture;  /* never appear */
    const char *bootrom_ver; /* VER payload; NULL means "SPRD3" */
    int start_datas;   /* START_DATA frames seen (stub/payload loads) */
    int final_reply;   /* reply code for the final exec */
    /* Reliability staging: bit N set = the (N+1)th open misbehaves. */
    int opens;             /* wait_open calls that succeeded */
    int closes;
    int syncs;             /* sync bytes written (or attempted) */
    int modes[16];         /* capture mode of each wait_open call */
    int wait_calls;
    unsigned silent_opens;      /* sync gets no reply on these opens */
    unsigned read_error_opens;  /* sync read errors on these opens */
    unsigned write_error_opens; /* sync write errors on these opens */
    int pending_read_error;
    int fdl1_silent_existing; /* FDL1 sync silent on the loaded-over
                                 handle; answers after reopen */
    int fdl1_silent_all;      /* FDL1 sync never answers */
    int present_at_arm; /* fresh capture must wait absent->present */
    const char *last_op; /* op tag for the staged error */
    int flush_note;      /* queue a best-effort note on sync write */
    char log[16384];
};

static void mock_reply(struct mock *m, uint16_t code) {
    uint8_t packet[4] = {(uint8_t)(code >> 8), (uint8_t)code, 0, 0};
    size_t n = unlock_frame_encode(packet, 4, m->crc16, m->rx + m->rx_len,
                                   sizeof(m->rx) - m->rx_len);
    m->rx_len += n;
}

static void mock_reply_ver(struct mock *m, const char *ver) {
    uint8_t packet[160];
    size_t vlen = strlen(ver) + 1; /* NUL-terminated, as on the wire */
    size_t n;
    packet[0] = 0;
    packet[1] = 0x81;
    packet[2] = (uint8_t)(vlen >> 8);
    packet[3] = (uint8_t)vlen;
    memcpy(packet + 4, ver, vlen);
    n = unlock_frame_encode(packet, 4 + vlen, m->crc16, m->rx + m->rx_len,
                            sizeof(m->rx) - m->rx_len);
    m->rx_len += n;
}

static long mock_last_error(void *vctx) {
    (void)vctx;
    return -42;
}

static const char *mock_last_op(void *vctx) {
    return ((struct mock *)vctx)->last_op;
}

static int mock_take_note(void *vctx, char *buf, size_t buf_len) {
    struct mock *m = vctx;
    if (!m->flush_note || !buf_len)
        return 0;
    m->flush_note = 0;
    snprintf(buf, buf_len,
             "FlushFileBuffers refused error=1 after successful "
             "WriteFile; ignored (best-effort)");
    return 1;
}

static int mock_wait_open(void *vctx, int wait_seconds, int mode,
                          char *describe, size_t len, unlock_log_fn log,
                          void *log_ctx) {
    struct mock *m = vctx;
    (void)wait_seconds;
    if (m->wait_calls < 16)
        m->modes[m->wait_calls] = mode;
    m->wait_calls++;
    if (m->fail_capture)
        return -1;
    if (m->present_at_arm && mode == UNLOCK_CAPTURE_FRESH) {
        /* Emulate the transport gate contract: present at arm is not
         * captured; absent, then a fresh present that settles. The
         * gate itself is unit-tested directly below. */
        struct unlock_capture_gate gate;
        int events = 0;
        unlock_capture_gate_init(&gate, mode);
        if (unlock_capture_gate_observe(&gate, 1, "dev|COM17|sprdvcom",
                                        1000, &events) !=
                UNLOCK_GATE_WAIT_ABSENT ||
            !(events & UNLOCK_GATE_EVENT_PRESENT_AT_ARM))
            return -1;
        if (log)
            log(log_ctx,
                "stage: capture-present-at-arm instance=dev port=COM17 "
                "service=sprdvcom t+0ms; unplug it, then plug it in "
                "again holding Home/Back");
        if (unlock_capture_gate_observe(&gate, 0, NULL, 2000, &events) !=
                UNLOCK_GATE_WAIT_PRESENT ||
            !(events & UNLOCK_GATE_EVENT_BECAME_ABSENT))
            return -1;
        if (unlock_capture_gate_observe(&gate, 1, "dev|COM17|sprdvcom",
                                        3000, &events) !=
            UNLOCK_GATE_WAIT_SETTLE)
            return -1;
        if (unlock_capture_gate_observe(
                &gate, 1, "dev|COM17|sprdvcom",
                3000 + UNLOCK_SETTLE_MS, &events) !=
            UNLOCK_GATE_OPEN_NOW)
            return -1;
    }
    m->opens++;
    snprintf(describe, len, "connected through libusb");
    return 0;
}

static int mock_write(void *vctx, const uint8_t *buf, size_t len,
                      int timeout_ms) {
    struct mock *m = vctx;
    (void)timeout_ms;
    if (len == 1 && buf[0] == 0x7e) { /* sync -> VER */
        unsigned open_bit = m->opens > 0 ? 1u << (m->opens - 1) : 0;
        m->syncs++;
        if (open_bit & m->write_error_opens) {
            m->last_op = "WriteFile";
            return -1; /* stale handle: write fails */
        }
        if (open_bit & m->read_error_opens) {
            m->last_op = "ReadFile";
            m->pending_read_error = 1;
            return 0;
        }
        if (open_bit & m->silent_opens)
            return 0; /* stale handle: sync swallowed, no reply */
        if (!m->crc16 && m->fdl1_silent_all)
            return 0;
        if (!m->crc16 && m->fdl1_silent_existing && m->opens == 1)
            return 0; /* FDL1 re-enumerated: old handle is stale */
        if (m->crc16) /* BootROM stage */
            mock_reply_ver(m, m->bootrom_ver ? m->bootrom_ver : "SPRD3");
        else /* FDL1 stage */
            mock_reply_ver(m, "Spreadtrum Boot Block version 1.1");
        return 0;
    }
    /* Decode one frame. */
    {
        uint8_t pkt[8192];
        size_t o = 0, i;
        uint16_t cmd;
        for (i = 1; i + 1 < len; i++) {
            uint8_t b = buf[i];
            if (b == 0x7d)
                b = (uint8_t)(buf[++i] ^ 0x20);
            if (o < sizeof(pkt))
                pkt[o++] = b;
        }
        if (o < 6)
            return -1;
        cmd = (uint16_t)((pkt[0] << 8) | pkt[1]);
        if (cmd == 0x01)
            m->start_datas++;
        if (cmd == 0x01 && o >= 12) /* START_DATA addr */
            m->last_start_addr = ((uint32_t)pkt[4] << 24) |
                                 ((uint32_t)pkt[5] << 16) |
                                 ((uint32_t)pkt[6] << 8) | pkt[7];
        if (m->fail_stub && m->last_start_addr == T820_EXEC_ADDR &&
            cmd == 0x01) {
            mock_reply(m, 0x84);
            return 0;
        }
        if (cmd == 0x04) { /* EXEC_DATA */
            m->execs++;
            if (m->execs == 3) { /* final exec */
                mock_reply(m, (uint16_t)m->final_reply);
                return 0;
            }
            mock_reply(m, 0x80);
            if (m->execs == 2)
                m->crc16 = 0; /* FDL1 running: additive checksum */
            return 0;
        }
        mock_reply(m, 0x80);
    }
    return 0;
}

static int mock_read(void *vctx, uint8_t *buf, size_t len, int timeout_ms) {
    struct mock *m = vctx;
    size_t n;
    (void)timeout_ms;
    if (m->pending_read_error) {
        m->pending_read_error = 0;
        return -1;
    }
    if (!m->rx_len)
        return 0;
    n = m->rx_len < len ? m->rx_len : len;
    memcpy(buf, m->rx, n);
    memmove(m->rx, m->rx + n, m->rx_len - n);
    m->rx_len -= n;
    return (int)n;
}

static void mock_close(void *vctx) { ((struct mock *)vctx)->closes++; }

static void collect_log(void *ctx, const char *line) {
    struct mock *m = ctx;
    strncat(m->log, line, sizeof(m->log) - strlen(m->log) - 2);
    strcat(m->log, "\n");
}

static void make_payloads(void) {
    static const char *files[] = {T820_STUB_FILE, "fdl1-boot.bin",
                                  "fdl2-cboot.bin", "trustos_a.bin",
                                  "teecfg_a.bin", "sml_a.bin"};
    size_t i;
    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        FILE *f = fopen(files[i], "wb");
        uint8_t buf[9000];
        size_t j;
        for (j = 0; j < sizeof(buf); j++)
            buf[j] = (uint8_t)(j * 31 + i); /* includes 0x7d/0x7e bytes */
        fwrite(buf, 1, i == 0 ? 96 : sizeof(buf), f);
        fclose(f);
    }
}

static struct unlock_plan good_plan(const char *device) {
    struct unlock_plan plan;
    int i;
    memset(&plan, 0, sizeof(plan));
    snprintf(plan.device, sizeof(plan.device), "%s", device);
    snprintf(plan.confirm_device, sizeof(plan.confirm_device), "%s",
             device);
    plan.wait_seconds = 300;
    plan.exec_addr = T820_EXEC_ADDR;
    plan.nfdl = T820_FDL_COUNT;
    for (i = 0; i < T820_FDL_COUNT; i++) {
        snprintf(plan.fdl[i].file, sizeof(plan.fdl[i].file), "%s",
                 t820_payloads[i].file);
        plan.fdl[i].addr = t820_payloads[i].addr;
    }
    plan.exec = 1;
    return plan;
}

static enum unlock_stage probe_mock(struct mock *m, const char *device) {
    struct transport t = {m,          mock_wait_open, mock_write,
                          mock_read,  mock_close,     mock_last_error,
                          mock_last_op, mock_take_note};
    struct unlock_plan plan;
    memset(&plan, 0, sizeof(plan));
    snprintf(plan.device, sizeof(plan.device), "%s", device);
    snprintf(plan.confirm_device, sizeof(plan.confirm_device), "%s",
             device);
    plan.wait_seconds = 300;
    memset(m->log, 0, sizeof(m->log));
    m->rx_len = 0;
    m->crc16 = 1;
    m->execs = 0;
    m->start_datas = 0;
    m->last_start_addr = 0;
    return unlock_probe(&t, &plan, collect_log, m);
}

static enum unlock_stage run_mock(struct mock *m, const char *device) {
    struct transport t = {m,          mock_wait_open, mock_write,
                          mock_read,  mock_close,     mock_last_error,
                          mock_last_op, mock_take_note};
    struct unlock_plan plan = good_plan(device);
    memset(m->log, 0, sizeof(m->log));
    m->rx_len = 0;
    m->crc16 = 1;
    m->execs = 0;
    m->start_datas = 0;
    m->last_start_addr = 0;
    return unlock_run(&t, &plan, collect_log, m);
}

int main(void) {
    static const char *devices[] = {
        "anbernic-rg-cube", "anbernic-rg-slide", "anbernic-rg406h",
        "anbernic-rg406v",  "anbernic-rg476h",   "anbernic-rg556",
    };
#ifdef _WIN32
    char dir[MAX_PATH];
#else
    char dir[] = "/tmp/unlock-t820-test-XXXXXX";
#endif
    struct mock m;
    size_t i;
    char err[256];
    struct unlock_plan plan;

    /* Checksum vectors: CRC-16/XMODEM of "123456789" is 0x31c3. */
    CHECK(unlock_crc16_xmodem((const uint8_t *)"123456789", 9) == 0x31c3,
          "crc16 xmodem vector");
    CHECK(unlock_checksum_fdl((const uint8_t *)"\x00\x80\x00\x00", 4) ==
              0xff7f,
          "fdl checksum vector");

#ifdef _WIN32
    if (!GetTempPathA(sizeof(dir), dir) ||
        !GetTempFileNameA(dir, "ult", 0, dir) || !DeleteFileA(dir) ||
        !CreateDirectoryA(dir, NULL) || _chdir(dir)) {
        printf("FAIL: temp dir\n");
        return 1;
    }
#else
    if (!mkdtemp(dir) || chdir(dir)) {
        printf("FAIL: temp dir\n");
        return 1;
    }
#endif
    make_payloads();

    /* Full sequence per device. */
    for (i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        memset(&m, 0, sizeof(m));
        m.final_reply = 0x80;
        CHECK(run_mock(&m, devices[i]) == UNLOCK_OK, devices[i]);
        CHECK(strstr(m.log, "fdl loaded: sml_a.bin") != NULL,
              "payload evidence logged");
        CHECK(strstr(m.log, "stage: done") != NULL, "done logged");
    }

    /* Final exec tolerates INCOMPATIBLE_PARTITION. */
    memset(&m, 0, sizeof(m));
    m.final_reply = 0x96;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_OK, "0x96 tolerated");

    /* Failure staging. */
    memset(&m, 0, sizeof(m));
    m.fail_capture = 1;
    m.final_reply = 0x80;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_ERR_CAPTURE, "capture stage");

    memset(&m, 0, sizeof(m));
    m.fail_stub = 1;
    m.final_reply = 0x80;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_ERR_STUB, "stub stage");
    CHECK(strstr(m.log, "error: stub:") != NULL, "stub error logged");

    memset(&m, 0, sizeof(m));
    m.final_reply = 0x84;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_ERR_EXEC, "exec stage");

    /* Identity gate: a BootROM VER that isn't exactly "SPRD3" aborts
     * before the stub — no START_DATA (stub/payload load) and no exec
     * may be sent to unidentified hardware. "SPRD4:AutoD" is the
     * uboot autodloader, not the BootROM. */
    {
        static const char *bad_vers[] = {"SPRD4:AutoD", "", "SPRD2",
                                         "SPRD3x", "Spreadtrum"};
        size_t v;
        for (v = 0; v < sizeof(bad_vers) / sizeof(bad_vers[0]); v++) {
            memset(&m, 0, sizeof(m));
            m.final_reply = 0x80;
            m.bootrom_ver = bad_vers[v];
            CHECK(run_mock(&m, devices[0]) == UNLOCK_ERR_IDENTITY,
                  "identity stage on VER mismatch");
            CHECK(m.start_datas == 0, "no stub sent on identity mismatch");
            CHECK(m.execs == 0, "no exec sent on identity mismatch");
            CHECK(strstr(m.log, "error: identity:") != NULL,
                  "identity error logged");
        }
    }
    /* The honest limit is logged on the good path too: SPRD3 cannot
     * distinguish a T820 from other Unisoc chips. */
    memset(&m, 0, sizeof(m));
    m.final_reply = 0x80;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_OK, "SPRD3 proceeds");
    CHECK(strstr(m.log, "identity-warning") != NULL,
          "identity limit logged");
    CHECK(strstr(m.log, "bootrom_ver=\"SPRD3\"") != NULL,
          "bootrom ver logged");

    /* Probe: handshake only. Success sends zero START_DATA/exec
     * frames; VER mismatch is the identity abort; capture failure
     * stages as capture. The device is untouched either way. */
    for (i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        memset(&m, 0, sizeof(m));
        CHECK(probe_mock(&m, devices[i]) == UNLOCK_OK, "probe ok");
        CHECK(m.start_datas == 0, "probe sends no START_DATA");
        CHECK(m.execs == 0, "probe sends no exec");
        CHECK(strstr(m.log, "stage: probe-ok") != NULL, "probe-ok logged");
        CHECK(strstr(m.log, "bootrom_ver=\"SPRD3\"") != NULL,
              "probe logs VER");
        CHECK(strstr(m.log, "capture-seconds") != NULL,
              "probe logs timing");
    }
    memset(&m, 0, sizeof(m));
    m.bootrom_ver = "SPRD4:AutoD";
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_ERR_IDENTITY,
          "probe identity abort on VER mismatch");
    CHECK(m.start_datas == 0 && m.execs == 0,
          "probe mismatch sends nothing");
    memset(&m, 0, sizeof(m));
    m.fail_capture = 1;
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_ERR_CAPTURE,
          "probe capture stage");

    /* --- reliability: settle gate, reopen, absent->present ------- */

    /* Capture gate: fresh mode ignores a device present at arm until
     * it disappears and reappears; the candidate must then be stable
     * for the whole settle window; an identity change restarts it. */
    {
        struct unlock_capture_gate gate;
        int events = 0;
        unlock_capture_gate_init(&gate, UNLOCK_CAPTURE_FRESH);
        CHECK(unlock_capture_gate_observe(&gate, 1, "a|COM17|sprdvcom",
                                          1000, &events) ==
                  UNLOCK_GATE_WAIT_ABSENT,
              "gate: present at arm waits for unplug");
        CHECK(events & UNLOCK_GATE_EVENT_PRESENT_AT_ARM,
              "gate: present-at-arm event");
        CHECK(unlock_capture_gate_observe(&gate, 1, "a|COM17|sprdvcom",
                                          5000, &events) ==
                  UNLOCK_GATE_WAIT_ABSENT,
              "gate: still present, still waiting (no stale capture)");
        CHECK(unlock_capture_gate_observe(&gate, 0, NULL, 6000,
                                          &events) ==
                  UNLOCK_GATE_WAIT_PRESENT,
              "gate: absent after unplug");
        CHECK(events & UNLOCK_GATE_EVENT_BECAME_ABSENT,
              "gate: became-absent event");
        CHECK(unlock_capture_gate_observe(&gate, 1, "a|COM17|sprdvcom",
                                          7000, &events) ==
                  UNLOCK_GATE_WAIT_SETTLE,
              "gate: fresh plug-in settles first");
        CHECK(events & UNLOCK_GATE_EVENT_FIRST_SEEN,
              "gate: first-seen event");
        CHECK(unlock_capture_gate_observe(
                  &gate, 1, "a|COM17|sprdvcom",
                  7000 + UNLOCK_SETTLE_MS - 1, &events) ==
                  UNLOCK_GATE_WAIT_SETTLE,
              "gate: not open before settle window ends");
        CHECK(unlock_capture_gate_observe(&gate, 1, "b|COM18|sprdvcom",
                                          7400, &events) ==
                  UNLOCK_GATE_WAIT_SETTLE,
              "gate: identity change restarts settle");
        CHECK(events & UNLOCK_GATE_EVENT_IDENTITY_CHANGED,
              "gate: identity-changed event");
        CHECK(unlock_capture_gate_observe(
                  &gate, 1, "b|COM18|sprdvcom",
                  7400 + UNLOCK_SETTLE_MS, &events) ==
                  UNLOCK_GATE_OPEN_NOW,
              "gate: stable identity opens");
        CHECK(events & UNLOCK_GATE_EVENT_SETTLED, "gate: settled event");
        /* Present but not openable (another driver) is no candidate. */
        unlock_capture_gate_init(&gate, UNLOCK_CAPTURE_FRESH);
        CHECK(unlock_capture_gate_observe(&gate, 0, NULL, 0, &events) ==
                  UNLOCK_GATE_WAIT_PRESENT,
              "gate: absent at arm waits for plug-in");
        CHECK(unlock_capture_gate_observe(&gate, 1, NULL, 1000,
                                          &events) ==
                  UNLOCK_GATE_WAIT_PRESENT,
              "gate: other-driver present is not a candidate");
        /* Reopen mode: already-present is legitimate (FDL1), but the
         * settle still applies. */
        unlock_capture_gate_init(&gate, UNLOCK_CAPTURE_REOPEN);
        CHECK(unlock_capture_gate_observe(&gate, 1, "a|COM17|sprdvcom",
                                          1000, &events) ==
                  UNLOCK_GATE_WAIT_SETTLE,
              "gate: reopen accepts present, still settles");
        CHECK(!(events & UNLOCK_GATE_EVENT_PRESENT_AT_ARM),
              "gate: reopen has no present-at-arm refusal");
        CHECK(unlock_capture_gate_observe(
                  &gate, 1, "a|COM17|sprdvcom",
                  1000 + UNLOCK_SETTLE_MS, &events) ==
                  UNLOCK_GATE_OPEN_NOW,
              "gate: reopen opens after settle");
    }

    /* Probe reopen: first open's syncs are swallowed (stale handle),
     * the tool closes, re-enumerates and succeeds on the second
     * open — sending only sync bytes the whole time. */
    memset(&m, 0, sizeof(m));
    m.silent_opens = 0x1; /* first open silent */
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_OK,
          "probe reopen after no-answer succeeds");
    CHECK(m.opens == 2, "probe reopened once");
    CHECK(m.modes[0] == UNLOCK_CAPTURE_FRESH &&
              m.modes[1] == UNLOCK_CAPTURE_REOPEN,
          "probe first capture fresh, retry reopen");
    CHECK(m.syncs == 4, "probe syncs: 3 swallowed + 1 answered");
    CHECK(m.start_datas == 0 && m.execs == 0,
          "probe reopen sends only sync bytes");
    CHECK(strstr(m.log, "handshake-reopen") != NULL, "reopen logged");
    CHECK(strstr(m.log, "handshake-sync open=1 sync=1") != NULL,
          "sync attempts logged with open/sync numbers");

    /* Read error on the first open: dead handle, reopen, succeed. */
    memset(&m, 0, sizeof(m));
    m.read_error_opens = 0x1;
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_OK,
          "probe reopen after read error succeeds");
    CHECK(m.opens == 2 && m.syncs == 2,
          "read error reopens immediately, no syncs wasted");
    CHECK(strstr(m.log, "read-error=-42 op=ReadFile") != NULL,
          "read error code and op logged");

    /* Write error likewise. */
    memset(&m, 0, sizeof(m));
    m.write_error_opens = 0x1;
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_OK,
          "probe reopen after write error succeeds");
    CHECK(m.opens == 2, "write error reopened");
    CHECK(strstr(m.log, "write-error=-42 op=WriteFile") != NULL,
          "write error code and op logged");

    /* Best-effort flush refusal (sprdvcom ERROR_INVALID_FUNCTION,
     * 2026-12-31 rehearsal cycle 1): the write still succeeds, the
     * probe completes, and the refusal is logged as a note — never
     * as a write error or a reopen. */
    memset(&m, 0, sizeof(m));
    m.flush_note = 1;
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_OK,
          "flush refusal does not fail the probe");
    CHECK(m.opens == 1 && m.syncs == 1,
          "flush refusal causes no reopen");
    CHECK(strstr(m.log, "transport-note FlushFileBuffers refused") !=
              NULL,
          "flush refusal logged as transport note");
    CHECK(strstr(m.log, "write-error") == NULL,
          "flush refusal is not a write error");

    /* Bounded: a device that never answers fails the handshake stage
     * after a fixed number of opens/syncs — no infinite loop, and
     * still nothing but sync bytes sent. */
    memset(&m, 0, sizeof(m));
    m.silent_opens = 0xff;
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_ERR_HANDSHAKE,
          "probe never-answers stages as handshake");
    CHECK(m.opens == 4, "probe opens bounded at 4");
    CHECK(m.syncs == 12, "probe syncs bounded at 3 per open");
    CHECK(m.start_datas == 0 && m.execs == 0,
          "bounded probe sends only sync bytes");

    /* Present at arm: fresh capture waits for unplug/replug, then
     * captures; the stale window is never handshaked. */
    memset(&m, 0, sizeof(m));
    m.present_at_arm = 1;
    CHECK(probe_mock(&m, devices[0]) == UNLOCK_OK,
          "probe present-at-arm replug succeeds");
    CHECK(m.modes[0] == UNLOCK_CAPTURE_FRESH, "present-at-arm is fresh");
    CHECK(strstr(m.log, "capture-present-at-arm") != NULL,
          "present-at-arm logged with guidance");
    CHECK(m.syncs == 1, "no sync sent to the stale window");

    /* FDL1 re-handshake: silent on the handle FDL1 was loaded over
     * (re-enumeration), answers after reopen; stub/FDL1 are not
     * replayed (START_DATA count is stub+FDL1+4 payloads = 6). */
    memset(&m, 0, sizeof(m));
    m.final_reply = 0x80;
    m.fdl1_silent_existing = 1;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_OK,
          "run FDL1 reopen succeeds");
    CHECK(m.opens == 2, "FDL1 reopened once");
    CHECK(m.modes[1] == UNLOCK_CAPTURE_REOPEN, "FDL1 reopen mode");
    CHECK(m.start_datas == 6, "FDL1 reopen replays no payload");
    CHECK(strstr(m.log, "fdl1-handshake-reopen") != NULL,
          "FDL1 reopen logged");

    /* FDL1 never answers: bounded, FDL1 stage, payloads after FDL1
     * never sent (START_DATA = stub + FDL1 only). */
    memset(&m, 0, sizeof(m));
    m.final_reply = 0x80;
    m.fdl1_silent_all = 1;
    CHECK(run_mock(&m, devices[0]) == UNLOCK_ERR_FDL1,
          "run FDL1 never-answers stages as fdl1");
    CHECK(m.start_datas == 2, "FDL1 failure sends no later payload");
    CHECK(m.opens == 4, "FDL1 opens bounded (existing + 3 reopens)");

    /* Probe validation: selection only, no sequence allowed. */
    plan = good_plan(devices[0]);
    CHECK(unlock_probe_validate(&plan, err, sizeof(err)) != 0,
          "probe with full sequence refused");
    memset(&plan, 0, sizeof(plan));
    snprintf(plan.device, sizeof(plan.device), "%s", devices[0]);
    snprintf(plan.confirm_device, sizeof(plan.confirm_device), "%s",
             devices[0]);
    plan.wait_seconds = 300;
    CHECK(unlock_probe_validate(&plan, err, sizeof(err)) == 0,
          "bare probe plan ok");
    plan.confirm_device[0] = '\0';
    CHECK(unlock_probe_validate(&plan, err, sizeof(err)) != 0,
          "probe missing --confirm-device refused");
    snprintf(plan.confirm_device, sizeof(plan.confirm_device), "%s",
             "anbernic-rg405m");
    CHECK(unlock_probe_validate(&plan, err, sizeof(err)) != 0,
          "probe mismatched --confirm-device refused");
    snprintf(plan.device, sizeof(plan.device), "%s", "anbernic-rg405m");
    snprintf(plan.confirm_device, sizeof(plan.confirm_device), "%s",
             "anbernic-rg405m");
    CHECK(unlock_probe_validate(&plan, err, sizeof(err)) != 0,
          "probe non-T820 device refused");

    /* Plan validation refusals (identity + T820 parameters). */
    plan = good_plan("anbernic-rg405m"); /* T618, not supported */
    CHECK(unlock_plan_validate(&plan, err, sizeof(err)) != 0,
          "non-T820 device refused");
    plan = good_plan(devices[0]);
    plan.exec_addr = 0x65015f08;
    CHECK(unlock_plan_validate(&plan, err, sizeof(err)) != 0,
          "wrong exec_addr refused");
    plan = good_plan(devices[0]);
    plan.fdl[2].addr = 0x1000;
    CHECK(unlock_plan_validate(&plan, err, sizeof(err)) != 0,
          "wrong load address refused");
    plan = good_plan(devices[0]);
    plan.confirm_device[0] = '\0';
    CHECK(unlock_plan_validate(&plan, err, sizeof(err)) != 0,
          "missing --confirm-device refused");
    plan = good_plan(devices[0]);
    snprintf(plan.confirm_device, sizeof(plan.confirm_device), "%s",
             "anbernic-rg556");
    CHECK(unlock_plan_validate(&plan, err, sizeof(err)) != 0,
          "mismatched --confirm-device refused");
    plan = good_plan(devices[0]);
    plan.exec = 0;
    CHECK(unlock_plan_validate(&plan, err, sizeof(err)) != 0,
          "missing exec refused");

    if (failures) {
        printf("%d failures\n", failures);
        return 1;
    }
    puts("all unlock-t820-native tests passed");
    return 0;
}
