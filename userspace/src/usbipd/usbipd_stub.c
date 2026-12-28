/*
 *
 * Copyright (C) 2005-2007 Takahiro Hirofuchi
 */

#define INITGUID

#include "usbip_windows.h"

#include "usbip_common.h"
#include "usbip_stub_api.h"
#include "usbip_setupdi.h"

#include <winsock2.h>
#include <stdlib.h>

typedef struct {
	const char	*id_inst;
	char	*devpath;
} devpath_ctx_t;

static int
walker_devpath(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data, devno_t devno, void *ctx)
{
	devpath_ctx_t	*pctx = (devpath_ctx_t *)ctx;
	PSP_DEVICE_INTERFACE_DETAIL_DATA	pdetail;
	char	*id_inst;

	id_inst = get_id_inst(dev_info, pdev_info_data);
	if (id_inst == NULL)
		return 0;
	if (strcmp(id_inst, pctx->id_inst) != 0) {
		free(id_inst);
		return 0;
	}
	free(id_inst);

	pdetail = get_intf_detail(dev_info, pdev_info_data, &GUID_DEVINTERFACE_STUB_USBIP);
	if (pdetail == NULL) {
		return 0;
	}
	pctx->devpath = _strdup(pdetail->DevicePath);
	free(pdetail);
	return 1;
}

static char *
get_device_path(const char *id_inst)
{
	devpath_ctx_t	devpath_ctx;
	int rc;

	devpath_ctx.id_inst = id_inst;
	rc = traverse_intfdevs(walker_devpath, &GUID_DEVINTERFACE_STUB_USBIP, &devpath_ctx);
	if (rc != 1) {
		if (rc < 0)
			dbg("traverse_intfdevs failed, returned: %d", rc);
		return NULL;
	}

	return devpath_ctx.devpath;
}

static BOOL
stub_ioctl(HANDLE hdev, DWORD code, void *out, DWORD outlen, DWORD *len)
{
	OVERLAPPED	ov = {0};
	BOOL	res;
	DWORD	error;

	ov.hEvent = CreateEvent(NULL, TRUE, FALSE, NULL);
	if (ov.hEvent == NULL) {
		dbg("stub_ioctl: cannot create event: 0x%lx", GetLastError());
		return FALSE;
	}
	res = DeviceIoControl(hdev, code, NULL, 0, out, outlen, len, &ov);
	if (!res && GetLastError() == ERROR_IO_PENDING)
		res = GetOverlappedResult(hdev, &ov, len, TRUE);
	error = res ? ERROR_SUCCESS : GetLastError();
	CloseHandle(ov.hEvent);
	SetLastError(error);
	return res;
}

static BOOL
get_devinfo(HANDLE hdev, ioctl_usbip_stub_devinfo_t *devinfo)
{
	DWORD	len;
	ULONG	build = 0;

	if (!stub_ioctl(hdev, IOCTL_USBIP_STUB_GET_BUILD, &build, sizeof(build), &len) ||
	    len != sizeof(build) || build != USBIP_STUB_BUILD_ID) {
		err("running Stub build mismatch: expected 0x%08lx, got 0x%08lx; unbind, install the matching Stub and restart Windows",
		    USBIP_STUB_BUILD_ID, build);
		return FALSE;
	}

	if (!stub_ioctl(hdev, IOCTL_USBIP_STUB_GET_DEVINFO, devinfo, sizeof(*devinfo), &len)) {
		err("get_devinfo: DeviceIoControl failed: err: 0x%lx", GetLastError());
		return FALSE;
	}
	if (len != sizeof(ioctl_usbip_stub_devinfo_t)) {
		err("get_devinfo: DeviceIoControl failed: invalid size: len: %lu", len);
		return FALSE;
	}

	return TRUE;
}

typedef struct {
	devno_t	devno;
	char	*id_inst;
} get_id_inst_ctx_t;

static int
walker_get_id_inst(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data, devno_t devno, void *ctx)
{
	get_id_inst_ctx_t	*pctx = (get_id_inst_ctx_t *)ctx;

	if (devno == pctx->devno) {
		pctx->id_inst = get_id_inst(dev_info, pdev_info_data);
		return pctx->id_inst != NULL ? 1 : ERR_GENERAL;
	}
	return 0;
}

static char *
get_devpath_from_devno(devno_t devno)
{
	get_id_inst_ctx_t	ctx;
	char	*devpath;
	int rc;

	ctx.devno = devno;
	rc = traverse_usbdevs(walker_get_id_inst, TRUE, &ctx);
	if (rc != 1) {
		dbg("traverse_usbdevs failed. traverse_usbdevs returned %d.", rc);
		return NULL;
	}

	devpath = get_device_path(ctx.id_inst);
	free(ctx.id_inst);

	return devpath;
}

static int
open_stub_device(devno_t devno, const char *devpath, struct usbip_usb_device *pudev, HANDLE *phdev, BOOL exporting)
{
	HANDLE	hdev;
	DWORD	len;
	ioctl_usbip_stub_devinfo_t	devinfo;

	if (devpath == NULL) {
		return ERR_NOTEXIST;
	}

	hdev = CreateFile(devpath, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
	if (hdev == INVALID_HANDLE_VALUE) {
		DWORD	error = GetLastError();
		dbg("cannot open device: %s, err: 0x%lx", devpath, error);
		return error == ERROR_SHARING_VIOLATION ? ERR_EXIST : ERR_DRIVER;
	}
	if (!get_devinfo(hdev, &devinfo)) {
		CloseHandle(hdev);
		return ERR_DRIVER;
	}
	memset(pudev, 0, sizeof(struct usbip_usb_device));
	pudev->busnum = 1;
	pudev->devnum = (int)devno;
	snprintf(pudev->path, USBIP_DEV_PATH_MAX, "%s", devpath);
	snprintf(pudev->busid, USBIP_BUS_ID_SIZE, "1-%hhu", devno);
	pudev->idVendor = devinfo.vendor;
	pudev->idProduct = devinfo.product;
	pudev->speed = devinfo.speed;
	pudev->bDeviceClass = devinfo.class;
	pudev->bDeviceSubClass = devinfo.subclass;
	pudev->bDeviceProtocol = devinfo.protocol;

	if (exporting && !stub_ioctl(hdev, IOCTL_USBIP_STUB_EXPORT, NULL, 0, &len)) {
		err("cannot export device: err: 0x%lx", GetLastError());
		CloseHandle(hdev);
		return ERR_DRIVER;
	}
	*phdev = hdev;
	return 0;
}

BOOL
build_udev(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data, devno_t devno, struct usbip_usb_device *pudev)
{
	HANDLE	hdev;
	char	*id_inst, *devpath;
	int	ret;

	id_inst = get_id_inst(dev_info, pdev_info_data);
	if (id_inst == NULL)
		return FALSE;
	devpath = get_device_path(id_inst);
	free(id_inst);
	ret = open_stub_device(devno, devpath, pudev, &hdev, FALSE);
	free(devpath);
	if (ret < 0)
		return FALSE;
	CloseHandle(hdev);
	return TRUE;
}

int
open_stub_dev(devno_t devno, struct usbip_usb_device *pudev, HANDLE *phdev)
{
	char	*devpath = get_devpath_from_devno(devno);
	int	ret = open_stub_device(devno, devpath, pudev, phdev, TRUE);

	free(devpath);
	return ret;
}
