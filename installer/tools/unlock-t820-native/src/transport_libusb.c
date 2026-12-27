/* Linux/macOS transport: libusb bulk to the vendor-specific
 * download-mode interface (1782:4d00). No kernel serial driver binds
 * it on either OS; macOS needs no elevation (and must not get it:
 * sudo breaks Apple Silicon accessory authorization).
 */
#ifndef _WIN32
#include "unlock.h"

#include <libusb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct usb_ctx {
    libusb_context *usb;
    libusb_device_handle *dev;
    uint8_t ep_in, ep_out;
};

static int usb_wait_open(void *vctx, int wait_seconds, char *describe,
                         size_t describe_len, unlock_log_fn log,
                         void *log_ctx) {
    struct usb_ctx *c = vctx;
    int waited = 0, reported_access = 0;
    if (libusb_init(&c->usb))
        return -1;
    for (;;) {
        libusb_device **list;
        ssize_t n = libusb_get_device_list(c->usb, &list), i;
        int found = 0, matches = 0;
        for (i = 0; i < n; i++) {
            struct libusb_device_descriptor d;
            if (!libusb_get_device_descriptor(list[i], &d) &&
                d.idVendor == T820_USB_VID && d.idProduct == T820_USB_PID)
                matches++;
        }
        if (matches > 1) {
            libusb_free_device_list(list, 1);
            if (log)
                log(log_ctx,
                    "error: capture: more than one download-mode device; "
                    "unplug the others");
            return -1;
        }
        for (i = 0; i < n && !found; i++) {
            struct libusb_device_descriptor desc;
            if (libusb_get_device_descriptor(list[i], &desc))
                continue;
            if (desc.idVendor != T820_USB_VID || desc.idProduct != T820_USB_PID)
                continue;
            found = 1;
            {
                int rc = libusb_open(list[i], &c->dev);
                if (rc == LIBUSB_ERROR_ACCESS && !reported_access) {
                    reported_access = 1;
                    if (log)
                        log(log_ctx,
                            "error: capture: permission denied opening "
                            "the download-mode device (udev rules / "
                            "accessory approval)");
                }
                if (rc) {
                    c->dev = NULL;
                    continue;
                }
            }
            /* Claim the vendor-specific interface and find bulk eps. */
            {
                struct libusb_config_descriptor *cfg;
                int iface, alt, ep, claimed = 0;
                if (libusb_get_active_config_descriptor(list[i], &cfg)) {
                    libusb_close(c->dev);
                    c->dev = NULL;
                    continue;
                }
                for (iface = 0; iface < cfg->bNumInterfaces && !claimed;
                     iface++)
                    for (alt = 0;
                         alt < cfg->interface[iface].num_altsetting && !claimed;
                         alt++) {
                        const struct libusb_interface_descriptor *d =
                            &cfg->interface[iface].altsetting[alt];
                        if (d->bInterfaceClass != LIBUSB_CLASS_VENDOR_SPEC)
                            continue;
                        for (ep = 0; ep < d->bNumEndpoints; ep++) {
                            const struct libusb_endpoint_descriptor *e =
                                &d->endpoint[ep];
                            if ((e->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
                                LIBUSB_TRANSFER_TYPE_BULK)
                                continue;
                            if (e->bEndpointAddress & LIBUSB_ENDPOINT_IN)
                                c->ep_in = e->bEndpointAddress;
                            else
                                c->ep_out = e->bEndpointAddress;
                        }
                        if (c->ep_in && c->ep_out &&
                            !libusb_claim_interface(c->dev, iface))
                            claimed = 1;
                    }
                libusb_free_config_descriptor(cfg);
                if (!claimed) {
                    libusb_close(c->dev);
                    c->dev = NULL;
                    c->ep_in = c->ep_out = 0;
                }
            }
        }
        libusb_free_device_list(list, 1);
        if (c->dev) {
            /* CDC-style line-state control transfer the BootROM expects
             * before the handshake (as flashing sends it). */
            libusb_control_transfer(c->dev, 0x21, 34, 0x601, 0, NULL, 0,
                                    1000);
            /* Readable identifiers for the log (evidence, not a gate:
             * no model-distinguishing descriptor is known, and the
             * serial is left out because run logs are shared). */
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
                             desc.idVendor, desc.idProduct, desc.bcdDevice,
                             mfr, prod);
                } else {
                    snprintf(describe, describe_len,
                             "connected through libusb");
                }
            }
            return 0;
        }
        if (waited >= wait_seconds)
            return -1;
        sleep(1);
        waited++;
    }
}

static int usb_write(void *vctx, const uint8_t *buf, size_t len,
                     int timeout_ms) {
    struct usb_ctx *c = vctx;
    size_t off = 0;
    while (off < len) {
        int done = 0;
        int rc = libusb_bulk_transfer(c->dev, c->ep_out,
                                      (unsigned char *)buf + off,
                                      (int)(len - off), &done,
                                      (unsigned)timeout_ms);
        if (rc || done == 0)
            return -1;
        off += (size_t)done;
    }
    return 0;
}

static int usb_read(void *vctx, uint8_t *buf, size_t len, int timeout_ms) {
    struct usb_ctx *c = vctx;
    int done = 0;
    int rc = libusb_bulk_transfer(c->dev, c->ep_in, buf, (int)len, &done,
                                  (unsigned)timeout_ms);
    if (rc == LIBUSB_ERROR_TIMEOUT)
        return done > 0 ? done : 0;
    if (rc)
        return -1;
    return done;
}

static void usb_close(void *vctx) {
    struct usb_ctx *c = vctx;
    if (c->dev)
        libusb_close(c->dev);
    c->dev = NULL;
    if (c->usb)
        libusb_exit(c->usb);
    c->usb = NULL;
}

struct transport *transport_platform(void) {
    struct transport *t = calloc(1, sizeof(*t));
    if (!t)
        return NULL;
    t->ctx = calloc(1, sizeof(struct usb_ctx));
    t->wait_open = usb_wait_open;
    t->write = usb_write;
    t->read = usb_read;
    t->close = usb_close;
    return t;
}

void transport_platform_free(struct transport *t) {
    if (!t)
        return;
    free(t->ctx);
    free(t);
}
#endif /* !_WIN32 */
