// SPDX-License-Identifier: GPL-3.0-or-later
/*
 * The patched uMTP Responder with its endpoints on sockets (linux/tests/test_umtprd_patch.py):
 * harness <folder> <ep0 fd> <in fd> <out fd> <interrupt fd>. Everything but main() is the responder's
 * own code; umtprd.c is compiled with -Dmain=umtprd_main for io_thread and mtp_context.
 */
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buildconf.h"
#include "mtp.h"
#include "mtp_watch.h"
#include "usb_gadget.h"
#include "usb_gadget_fct.h"

extern mtp_ctx * mtp_context;

int main(int argc, char ** argv)
{
	usb_gadget * usb;
	int i;

	if (argc != 6)
		return 2;

	umtp_watch_start();
	mtp_context = mtp_init_responder();
	if (!mtp_context)
		return 2;
	mtp_context->wrbuffer = calloc(1, mtp_context->usb_wr_buffer_max_size);
	mtp_context->rdbuffer = calloc(1, mtp_context->usb_rd_buffer_max_size);
	mtp_context->rdbuffer2 = calloc(1, mtp_context->usb_rd_buffer_max_size);
	mtp_add_storage(mtp_context, argv[1], "games", -1, -1, UMTP_STORAGE_READWRITE);

	usb = calloc(1, sizeof(*usb));
	usb->usb_device = atoi(argv[2]);
	for (i = 0; i < 3; i++)
		usb->ep_handles[i] = -1;
	usb->ep_handles[EP_DESCRIPTOR_IN] = atoi(argv[3]);
	usb->ep_handles[EP_DESCRIPTOR_OUT] = atoi(argv[4]);
	usb->ep_handles[EP_DESCRIPTOR_INT_IN] = atoi(argv[5]);
	usb->thread_not_started = 1;
	mtp_set_usb_handle(mtp_context, usb, 512);

	handle_ffs_ep0(usb);
	return 0;
}
