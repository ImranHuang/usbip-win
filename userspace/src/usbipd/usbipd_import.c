#include "usbipd.h"

#include "usbip_network.h"
#include "usbipd_stub.h"
#include "usbip_setupdi.h"
#include "usbip_forward.h"

typedef struct {
	HANDLE	hdev;
	SOCKET	sockfd;
} forwarder_ctx_t;

static VOID CALLBACK
forwarder_stub(PTP_CALLBACK_INSTANCE inst, PVOID ctx, PTP_WORK work)
{
	forwarder_ctx_t	*pctx = (forwarder_ctx_t *)ctx;

	dbg("stub forwarding started");

	usbip_forward((HANDLE)pctx->sockfd, pctx->hdev, TRUE);

	closesocket(pctx->sockfd);
	CloseHandle(pctx->hdev);
	free(pctx);

	CloseThreadpoolWork(work);

	dbg("stub forwarding stopped");
}

int
recv_request_import(SOCKET sockfd)
{
	struct op_import_request req;
	struct usbip_usb_device	udev;
	forwarder_ctx_t	*pctx;
	PTP_WORK	work;
	devno_t	devno;
	int rc;

	memset(&req, 0, sizeof(req));

	rc = usbip_net_recv(sockfd, &req, sizeof(req));
	if (rc < 0) {
		dbg("usbip_net_recv failed: import request");
		return -1;
	}
	PACK_OP_IMPORT_REQUEST(0, &req);

	devno = get_devno_from_busid(req.busid);
	if (devno == 0) {
		dbg("invalid bus id: %s", req.busid);
		usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_NODEV);
		return -1;
	}

	usbip_net_set_keepalive(sockfd);

	/* should set TCP_NODELAY for usbip */
	usbip_net_set_nodelay(sockfd);

	pctx = (forwarder_ctx_t *)malloc(sizeof(forwarder_ctx_t));
	if (pctx == NULL) {
		usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_ERROR);
		return -1;
	}
	rc = open_stub_dev(devno, &udev, &pctx->hdev);
	if (rc < 0) {
		free(pctx);
		err("failed to export device: %s, err:%d", req.busid, rc);
		if (rc == ERR_NOTEXIST)
			usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_NODEV);
		else if (rc == ERR_EXIST)
			usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_DEV_BUSY);
		else
			usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_DEV_ERR);
		return -1;
	}
	pctx->sockfd = sockfd;
	work = CreateThreadpoolWork(forwarder_stub, pctx, NULL);
	if (work == NULL) {
		dbg("failed to create thread pool work: error: %lx", GetLastError());
		usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_ERROR);
		CloseHandle(pctx->hdev);
		free(pctx);
		return -1;
	}

	rc = usbip_net_send_op_common(sockfd, OP_REP_IMPORT, ST_OK);
	if (rc < 0) {
		dbg("usbip_net_send_op_common failed: %#0x", OP_REP_IMPORT);
		goto failed;
	}

	usbip_net_pack_usb_device(1, &udev);

	rc = usbip_net_send(sockfd, &udev, sizeof(udev));
	if (rc < 0) {
		dbg("usbip_net_send failed: devinfo");
		goto failed;
	}

	/* The forwarder must own the socket only after the complete import reply. */
	SubmitThreadpoolWork(work);
	dbg("import request busid %s: complete", req.busid);

	return 0;

failed:
	CloseThreadpoolWork(work);
	CloseHandle(pctx->hdev);
	free(pctx);
	return -1;
}
