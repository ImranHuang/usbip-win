#pragma once

#include "stub_dev.h"
#include "usbip_proto.h"

typedef struct stub_pending_irp {
	PIRP	irp;
	volatile LONG refs;
} stub_pending_irp_t;

typedef struct stub_res {
	stub_pending_irp_t *pending_irp;
	BOOLEAN	unlink_requested;
	struct usbip_header	header;
	PVOID	data;
	int	data_len;
	LIST_ENTRY	list;
} stub_res_t;

#ifdef DBG
const char *dbg_stub_res(stub_res_t *sres, usbip_stub_dev_t* devstub);
#endif

stub_res_t *
create_stub_res(unsigned int cmd, unsigned long seqnum, int err, PVOID data, int data_len, ULONG n_pkts, BOOLEAN need_copy);
void free_stub_res(stub_res_t *sres);

void add_pending_stub_res(usbip_stub_dev_t *devstub, stub_res_t *sres, stub_pending_irp_t *pending);
void del_pending_stub_res(usbip_stub_dev_t *devstub, stub_res_t *sres);
BOOLEAN cancel_pending_stub_res(usbip_stub_dev_t *devstub, unsigned int seqnum);
void release_pending_irp(stub_pending_irp_t *pending);

NTSTATUS collect_done_stub_res(usbip_stub_dev_t *devstub, PIRP irp_read);

void reply_stub_req(usbip_stub_dev_t *devstub, stub_res_t *sres);

void reply_stub_req_hdr(usbip_stub_dev_t *devstub, unsigned int cmd, unsigned long seqnum);
void reply_stub_req_err(usbip_stub_dev_t *devstub, unsigned int cmd, unsigned long seqnum, int err);
void reply_stub_req_data(usbip_stub_dev_t *devstub, unsigned long seqnum, PVOID data, int data_len, BOOLEAN need_copy);
