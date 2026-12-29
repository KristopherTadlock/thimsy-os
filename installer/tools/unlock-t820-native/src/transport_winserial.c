/* Windows transport: plain Win32 serial over the sprdvcom COM port —
 * the same driver flashing uses, no WinUSB swap, no Channel9.dll.
 * The engine's driver-fix step runs before launch; if the only
 * download-mode binding is WinUSB this refuses instead of opening it.
 */
#ifdef _WIN32
#include "unlock.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <windows.h>
#include <setupapi.h>

struct win_ctx {
    HANDLE port;
};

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

/* One scan: find the sprdvcom COM port for 1782:4d00. Returns 1 and
 * fills port_name, 0 not present, -1 present only on another driver,
 * 2 more than one download-mode device (they share the USB id and
 * can't be told apart, so unlocking must refuse rather than open the
 * first). Every class is scanned, not just Ports: a WinUSB-bound
 * download-mode device is in the USBDevice class, and scanning Ports
 * alone made "present on another driver" unreachable for exactly the
 * binding this must refuse. A sprdvcom match wins over another-driver
 * nodes in the same scan (a composite parent on usbccgp beside its
 * sprdvcom interface is one usable device, not a conflict). */
static int scan_once(char *port_name, size_t port_len) {
    HDEVINFO set = SetupDiGetClassDevsA(NULL, "USB", NULL,
                                        DIGCF_PRESENT | DIGCF_ALLCLASSES);
    SP_DEVINFO_DATA info;
    DWORD idx;
    int other_driver = 0, matches = 0;
    if (port_len)
        port_name[0] = '\0';
    if (set == INVALID_HANDLE_VALUE)
        return 0;
    info.cbSize = sizeof(info);
    for (idx = 0; SetupDiEnumDeviceInfo(set, idx, &info); idx++) {
        char hwids[1024] = "", service[256] = "";
        HKEY key;
        if (!SetupDiGetDeviceRegistryPropertyA(
                set, &info, SPDRP_HARDWAREID, NULL, (PBYTE)hwids,
                sizeof(hwids), NULL))
            continue;
        if (!contains_ci(hwids, "VID_1782&PID_4D00"))
            continue;
        SetupDiGetDeviceRegistryPropertyA(set, &info, SPDRP_SERVICE, NULL,
                                          (PBYTE)service, sizeof(service),
                                          NULL);
        if (!contains_ci(service, "sprdvcom")) {
            other_driver = 1;
            continue;
        }
        matches++;
        if (matches == 1) {
            key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0,
                                       DIREG_DEV, KEY_READ);
            if (key != INVALID_HANDLE_VALUE) {
                DWORD len = (DWORD)port_len, type = 0;
                if (RegQueryValueExA(key, "PortName", NULL, &type,
                                     (LPBYTE)port_name, &len) !=
                        ERROR_SUCCESS ||
                    type != REG_SZ)
                    port_name[0] = '\0';
                RegCloseKey(key);
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (matches > 1)
        return 2;
    if (matches == 1 && port_name[0])
        return 1;
    return other_driver ? -1 : 0;
}

static int win_wait_open(void *vctx, int wait_seconds, char *describe,
                         size_t describe_len, unlock_log_fn log,
                         void *log_ctx) {
    struct win_ctx *c = vctx;
    int waited = 0, reported_other = 0, other_polls = 0;
    char reported_busy[64] = "";
    for (;;) {
        char port[64] = "", path[80];
        int scan = scan_once(port, sizeof(port));
        if (scan == 2) {
            if (log)
                log(log_ctx,
                    "error: capture: more than one download-mode device; "
                    "unplug the others");
            return -1;
        }
        if (scan == 1) {
            DCB dcb;
            COMMTIMEOUTS timeouts;
            snprintf(path, sizeof(path), "\\\\.\\%s", port);
            c->port = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0,
                                  NULL, OPEN_EXISTING, 0, NULL);
            if (c->port != INVALID_HANDLE_VALUE) {
                memset(&dcb, 0, sizeof(dcb));
                dcb.DCBlength = sizeof(dcb);
                if (GetCommState(c->port, &dcb)) {
                    dcb.BaudRate = CBR_115200;
                    dcb.ByteSize = 8;
                    dcb.Parity = NOPARITY;
                    dcb.StopBits = ONESTOPBIT;
                    dcb.fDtrControl = DTR_CONTROL_ENABLE;
                    dcb.fRtsControl = RTS_CONTROL_ENABLE;
                    SetCommState(c->port, &dcb);
                }
                memset(&timeouts, 0, sizeof(timeouts));
                timeouts.ReadIntervalTimeout = 50;
                timeouts.ReadTotalTimeoutConstant = 1000;
                timeouts.WriteTotalTimeoutConstant = 5000;
                SetCommTimeouts(c->port, &timeouts);
                snprintf(describe, describe_len,
                         "connected through Unisoc's driver (%s)", port);
                return 0;
            }
            /* The exclusive open was refused. Another program holding
             * the port (a Unisoc tool, a serial terminal, Windows
             * probing the new COM port) is often transient, so keep
             * retrying until the wait runs out — but say so once per
             * port, in the wording the engine classifies, instead of
             * waiting silently and reporting a missing device. */
            {
                DWORD err = GetLastError();
                if ((err == ERROR_ACCESS_DENIED ||
                     err == ERROR_SHARING_VIOLATION) &&
                    strcmp(reported_busy, port) != 0) {
                    char msg[128];
                    snprintf(reported_busy, sizeof(reported_busy), "%s",
                             port);
                    snprintf(msg, sizeof(msg),
                             "serial port %s is in use by another program",
                             port);
                    if (log)
                        log(log_ctx, msg);
                }
            }
        } else if (scan == -1) {
            /* Only once it lasts: mid-enumeration the device can show
             * on a parent/other binding for a moment before sprdvcom
             * binds its interface. */
            if (++other_polls >= 20 && !reported_other) {
                reported_other = 1;
                if (log)
                    log(log_ctx,
                        "error: capture: download mode uses another driver, "
                        "not Unisoc's (SPRD U2S Diag); run the installer's "
                        "driver fix first");
            }
        }
        if (scan != -1)
            other_polls = 0;
        if (scan != 1)
            reported_busy[0] = '\0';
        Sleep(250);
        waited += 1; /* quarter-second polls; wait_seconds is a ceiling */
        if (waited >= wait_seconds * 4)
            return -1;
    }
}

static int win_write(void *vctx, const uint8_t *buf, size_t len,
                     int timeout_ms) {
    struct win_ctx *c = vctx;
    size_t off = 0;
    (void)timeout_ms;
    while (off < len) {
        DWORD done = 0;
        if (!WriteFile(c->port, buf + off, (DWORD)(len - off), &done,
                       NULL) ||
            done == 0)
            return -1;
        off += done;
    }
    return 0;
}

static int win_read(void *vctx, uint8_t *buf, size_t len, int timeout_ms) {
    struct win_ctx *c = vctx;
    DWORD done = 0;
    COMMTIMEOUTS timeouts;
    memset(&timeouts, 0, sizeof(timeouts));
    timeouts.ReadIntervalTimeout = 50;
    timeouts.ReadTotalTimeoutConstant = (DWORD)timeout_ms;
    SetCommTimeouts(c->port, &timeouts);
    if (!ReadFile(c->port, buf, (DWORD)len, &done, NULL))
        return -1;
    return (int)done;
}

static void win_close(void *vctx) {
    struct win_ctx *c = vctx;
    if (c->port && c->port != INVALID_HANDLE_VALUE)
        CloseHandle(c->port);
    c->port = NULL;
}

struct transport *transport_platform(void) {
    struct transport *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->ctx = calloc(1, sizeof(struct win_ctx));
    t->wait_open = win_wait_open;
    t->write = win_write;
    t->read = win_read;
    t->close = win_close;
    return t;
}

void transport_platform_free(struct transport *t) {
    if (!t)
        return;
    free(t->ctx);
    free(t);
}
#endif /* _WIN32 */
