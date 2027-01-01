/* Linux/macOS transport: libusb bulk to the vendor-specific
 * download-mode interface (1782:4d00). No kernel serial driver binds
 * it on either OS; macOS needs no elevation (and must not get it:
 * sudo breaks Apple Silicon accessory authorization).
 *
 * Capture goes through the same shared gate as Windows: FRESH mode
 * ignores a device already present at arm time until it is unplugged
 * and replugged (stale BootROM windows don't answer), and every open
 * waits for the same bus/address/port-path identity to be stable
 * across scans spanning UNLOCK_SETTLE_MS, so a mid-re-enumeration
 * device is never opened half-bound. Reopens re-enumerate from
 * scratch.
 */
#ifndef _WIN32
#include "unlock.h"

#include <libusb.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct usb_ctx {
    libusb_context *usb;
    libusb_device_handle *dev;
    int iface;
    uint8_t ep_in, ep_out;
    long last_error;
    const char *last_op; /* libusb call that produced last_error */
};

static void ulog(unlock_log_fn log, void *log_ctx, const char *fmt, ...) {
    char line[768];
    va_list ap;
    if (!log)
        return;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log(log_ctx, line);
}

/* Stable identity for one enumerated device: bus, address and the
 * hub port path. The address changes on re-enumeration, which is
 * exactly what the settle gate must notice. */
static void device_identity(libusb_device *dev, char *out, size_t out_len) {
    uint8_t ports[8];
    int n = libusb_get_port_numbers(dev, ports, sizeof(ports)), i;
    size_t used = 0;
    used += (size_t)snprintf(out + used, out_len - used, "bus=%u addr=%u path=",
                             libusb_get_bus_number(dev),
                             libusb_get_device_address(dev));
    for (i = 0; i < n && used + 4 < out_len; i++)
        used += (size_t)snprintf(out + used, out_len - used, "%s%u",
                                 i ? "." : "", ports[i]);
    if (n <= 0 && used + 2 < out_len)
        snprintf(out + used, out_len - used, "-");
}

/* Open + claim the vendor-specific interface of one device.
 * Returns 0 ok (ctx filled), else the libusb status. */
static int open_and_claim(struct usb_ctx *c, libusb_device *dev) {
    struct libusb_config_descriptor *cfg;
    int rc, iface, alt, ep;
    c->ep_in = c->ep_out = 0;
    c->iface = -1;
    rc = libusb_open(dev, &c->dev);
    if (rc) {
        c->dev = NULL;
        return rc;
    }
    rc = libusb_get_active_config_descriptor(dev, &cfg);
    if (rc) {
        libusb_close(c->dev);
        c->dev = NULL;
        return rc;
    }
    rc = LIBUSB_ERROR_NOT_FOUND;
    for (iface = 0; iface < cfg->bNumInterfaces && rc; iface++)
        for (alt = 0; alt < cfg->interface[iface].num_altsetting && rc;
             alt++) {
            const struct libusb_interface_descriptor *d =
                &cfg->interface[iface].altsetting[alt];
            uint8_t ep_in = 0, ep_out = 0;
            if (d->bInterfaceClass != LIBUSB_CLASS_VENDOR_SPEC)
                continue;
            for (ep = 0; ep < d->bNumEndpoints; ep++) {
                const struct libusb_endpoint_descriptor *e =
                    &d->endpoint[ep];
                if ((e->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
                    LIBUSB_TRANSFER_TYPE_BULK)
                    continue;
                if (e->bEndpointAddress & LIBUSB_ENDPOINT_IN)
                    ep_in = e->bEndpointAddress;
                else
                    ep_out = e->bEndpointAddress;
            }
            if (ep_in && ep_out) {
                rc = libusb_claim_interface(c->dev, iface);
                if (!rc) {
                    c->iface = iface;
                    c->ep_in = ep_in;
                    c->ep_out = ep_out;
                }
            }
        }
    libusb_free_config_descriptor(cfg);
    if (rc) {
        libusb_close(c->dev);
        c->dev = NULL;
        c->ep_in = c->ep_out = 0;
        c->iface = -1;
    }
    return rc;
}

#define POLL_MS 100
#define OPEN_RETRY_MS 500

static int usb_wait_open(void *vctx, int wait_seconds, int mode,
                         char *describe, size_t describe_len,
                         unlock_log_fn log, void *log_ctx) {
    struct usb_ctx *c = vctx;
    struct unlock_capture_gate gate;
    uint64_t arm_ms = unlock_now_ms();
    uint64_t deadline_ms = arm_ms + (uint64_t)wait_seconds * 1000u;
    uint64_t last_open_try_ms = 0;
    int reported_access = 0;
    long reported_open_error = 0;
    if (!c->usb) {
        int rc = libusb_init(&c->usb);
        if (rc) {
            c->last_error = rc;
            c->last_op = "libusb_init";
            return -1;
        }
    }
    unlock_capture_gate_init(&gate, mode);
    c->last_error = 0;
    c->last_op = NULL;
    ulog(log, log_ctx, "stage: capture-arm mode=%s wait=%ds t+0ms",
         mode == UNLOCK_CAPTURE_FRESH ? "fresh" : "reopen", wait_seconds);
    for (;;) {
        libusb_device **list = NULL;
        ssize_t n = libusb_get_device_list(c->usb, &list), i;
        libusb_device *match = NULL;
        char identity[256] = "";
        int matches = 0, events = 0;
        enum unlock_gate_decision decision;
        uint64_t now = unlock_now_ms();
        if (n < 0) {
            c->last_error = (long)n;
            c->last_op = "libusb_get_device_list";
            ulog(log, log_ctx,
                 "stage: capture-enumerate-failed error=%ld (%s) "
                 "t+%llums",
                 (long)n, libusb_error_name((int)n),
                 (unsigned long long)(now - arm_ms));
            return -1;
        }
        for (i = 0; i < n; i++) {
            struct libusb_device_descriptor d;
            if (!libusb_get_device_descriptor(list[i], &d) &&
                d.idVendor == T820_USB_VID && d.idProduct == T820_USB_PID) {
                matches++;
                match = list[i];
            }
        }
        if (matches > 1) {
            libusb_free_device_list(list, 1);
            ulog(log, log_ctx,
                 "error: capture: more than one download-mode device; "
                 "unplug the others");
            return -1;
        }
        if (match)
            device_identity(match, identity, sizeof(identity));
        decision = unlock_capture_gate_observe(
            &gate, matches > 0, identity[0] ? identity : NULL, now,
            &events);
        if (events & UNLOCK_GATE_EVENT_PRESENT_AT_ARM)
            ulog(log, log_ctx,
                 "stage: capture-present-at-arm %s t+%llums; a device "
                 "already connected when capture armed may be in a "
                 "stale download-mode window that will not answer: "
                 "unplug it, then plug it in again holding Home/Back",
                 identity, (unsigned long long)(now - arm_ms));
        if (events & UNLOCK_GATE_EVENT_BECAME_ABSENT)
            ulog(log, log_ctx,
                 "stage: capture-absent t+%llums; waiting for a fresh "
                 "plug-in",
                 (unsigned long long)(now - arm_ms));
        if (events & (UNLOCK_GATE_EVENT_FIRST_SEEN |
                      UNLOCK_GATE_EVENT_IDENTITY_CHANGED))
            ulog(log, log_ctx,
                 "stage: capture-first-seen %s t+%llums; settling "
                 "%dms before open",
                 identity, (unsigned long long)(now - arm_ms),
                 UNLOCK_SETTLE_MS);
        if (decision == UNLOCK_GATE_OPEN_NOW && match &&
            now - last_open_try_ms >=
                (last_open_try_ms ? OPEN_RETRY_MS : 0)) {
            int rc;
            last_open_try_ms = now;
            rc = open_and_claim(c, match);
            if (rc) {
                c->last_error = rc;
                c->last_op = "open_and_claim";
                if (rc == LIBUSB_ERROR_ACCESS && !reported_access) {
                    reported_access = 1;
                    ulog(log, log_ctx,
                         "error: capture: permission denied opening "
                         "the download-mode device (udev rules / "
                         "accessory approval)");
                } else if (reported_open_error != rc) {
                    reported_open_error = rc;
                    ulog(log, log_ctx,
                         "stage: capture-open-failed %s error=%d (%s) "
                         "t+%llums; retrying",
                         identity, rc, libusb_error_name(rc),
                         (unsigned long long)(now - arm_ms));
                }
            } else {
                /* CDC-style line-state control transfer the BootROM
                 * expects before the handshake (as flashing sends
                 * it). A failure is logged, not fatal here: the
                 * handshake + reopen path judges the result. */
                int crc = libusb_control_transfer(c->dev, 0x21, 34, 0x601,
                                                  0, NULL, 0, 1000);
                if (crc < 0)
                    ulog(log, log_ctx,
                         "stage: capture-line-state-failed error=%d "
                         "(%s) t+%llums",
                         crc, libusb_error_name(crc),
                         (unsigned long long)(now - arm_ms));
                ulog(log, log_ctx,
                     "stage: capture-open %s iface=%d ep_in=0x%02x "
                     "ep_out=0x%02x settled-ms=%llu t+%llums",
                     identity, c->iface, c->ep_in, c->ep_out,
                     (unsigned long long)(now -
                                          gate.candidate_since_ms),
                     (unsigned long long)(now - arm_ms));
                /* Readable identifiers for the log (evidence, not a
                 * gate: no model-distinguishing descriptor is known,
                 * and the serial is left out because run logs are
                 * shared). */
                {
                    struct libusb_device_descriptor desc;
                    char mfr[64] = "", prod[64] = "";
                    if (!libusb_get_device_descriptor(
                            libusb_get_device(c->dev), &desc)) {
                        if (desc.iManufacturer)
                            libusb_get_string_descriptor_ascii(
                                c->dev, desc.iManufacturer,
                                (unsigned char *)mfr, sizeof(mfr));
                        if (desc.iProduct)
                            libusb_get_string_descriptor_ascii(
                                c->dev, desc.iProduct,
                                (unsigned char *)prod, sizeof(prod));
                        snprintf(describe, describe_len,
                                 "connected through libusb (usb %04x:%04x "
                                 "bcdDevice %04x manufacturer \"%s\" "
                                 "product \"%s\")",
                                 desc.idVendor, desc.idProduct,
                                 desc.bcdDevice, mfr, prod);
                    } else {
                        snprintf(describe, describe_len,
                                 "connected through libusb");
                    }
                }
                libusb_free_device_list(list, 1);
                c->last_error = 0;
                c->last_op = NULL;
                return 0;
            }
        }
        libusb_free_device_list(list, 1);
        if (!matches)
            reported_open_error = 0;
        /* A candidate first seen just before the deadline still gets
         * its settle window + open attempt (2 s grace), so a plug-in
         * at the last moment isn't failed by the settle itself. */
        if (unlock_now_ms() >= deadline_ms &&
            !((decision == UNLOCK_GATE_WAIT_SETTLE ||
               decision == UNLOCK_GATE_OPEN_NOW) &&
              unlock_now_ms() < deadline_ms + 2000)) {
            ulog(log, log_ctx,
                 "stage: capture-timeout mode=%s waited-ms=%llu",
                 mode == UNLOCK_CAPTURE_FRESH ? "fresh" : "reopen",
                 (unsigned long long)(unlock_now_ms() - arm_ms));
            return -1;
        }
        usleep(POLL_MS * 1000);
    }
}

static int usb_write(void *vctx, const uint8_t *buf, size_t len,
                     int timeout_ms) {
    struct usb_ctx *c = vctx;
    size_t off = 0;
    if (!c->dev) {
        c->last_error = LIBUSB_ERROR_NO_DEVICE;
        c->last_op = "libusb_bulk_transfer(write)";
        return -1;
    }
    while (off < len) {
        int done = 0;
        int rc = libusb_bulk_transfer(c->dev, c->ep_out,
                                      (unsigned char *)buf + off,
                                      (int)(len - off), &done,
                                      (unsigned)timeout_ms);
        if (rc || done == 0) {
            c->last_error = rc ? rc : LIBUSB_ERROR_IO;
            c->last_op = "libusb_bulk_transfer(write)";
            return -1;
        }
        off += (size_t)done;
    }
    c->last_error = 0;
    c->last_op = NULL;
    return 0;
}

static int usb_read(void *vctx, uint8_t *buf, size_t len, int timeout_ms) {
    struct usb_ctx *c = vctx;
    int done = 0, rc;
    if (!c->dev) {
        c->last_error = LIBUSB_ERROR_NO_DEVICE;
        c->last_op = "libusb_bulk_transfer(read)";
        return -1;
    }
    rc = libusb_bulk_transfer(c->dev, c->ep_in, buf, (int)len, &done,
                              (unsigned)timeout_ms);
    if (rc == LIBUSB_ERROR_TIMEOUT)
        return done > 0 ? done : 0;
    if (rc) {
        c->last_error = rc;
        c->last_op = "libusb_bulk_transfer(read)";
        return -1;
    }
    if (done > 0) {
        c->last_error = 0;
        c->last_op = NULL;
    }
    return done;
}

static void usb_close(void *vctx) {
    struct usb_ctx *c = vctx;
    if (c->dev) {
        if (c->iface >= 0)
            libusb_release_interface(c->dev, c->iface);
        libusb_close(c->dev);
    }
    c->dev = NULL;
    c->iface = -1;
    c->ep_in = c->ep_out = 0;
    if (c->usb)
        libusb_exit(c->usb);
    c->usb = NULL;
}

static long usb_last_error(void *vctx) {
    return ((struct usb_ctx *)vctx)->last_error;
}

static const char *usb_last_op(void *vctx) {
    return ((struct usb_ctx *)vctx)->last_op;
}

struct transport *transport_platform(void) {
    struct transport *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->ctx = calloc(1, sizeof(struct usb_ctx));
    if (!t->ctx) {
        free(t);
        return NULL;
    }
    ((struct usb_ctx *)t->ctx)->iface = -1;
    t->wait_open = usb_wait_open;
    t->write = usb_write;
    t->read = usb_read;
    t->close = usb_close;
    t->last_error = usb_last_error;
    t->last_op = usb_last_op;
    /* No flush analog: bulk transfer completion is the write. */
    return t;
}

void transport_platform_free(struct transport *t) {
    if (!t)
        return;
    free(t->ctx);
    free(t);
}
#endif /* !_WIN32 */
