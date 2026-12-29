/*
 *
 * Copyright (C) 2005-2007 Takahiro Hirofuchi
 */

#define INITGUID

#include "usbip_windows.h"

#include "usbip_common.h"
#include "usbip_stub_api.h"
#include "usbip_setupdi.h"
#include "usbip_proto.h"

#include <winsock2.h>
#include <stdlib.h>
#include <cfgmgr32.h>
#include <usbioctl.h>
#include <usbiodef.h>
#pragma comment(lib, "cfgmgr32.lib")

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
get_devpath_from_devno(devno_t devno, char **id_inst)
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
	*id_inst = ctx.id_inst;

	return devpath;
}

/* Query the physical hub's port; bcdUSB alone does not describe link speed. */
static UCHAR
get_link_speed(const char *id_inst, USHORT vendor, USHORT product)
{
	DEVINST device, hub;
	ULONG port = 0, size = sizeof(port), type, chars;
	char hub_id[MAX_DEVICE_ID_LEN], *paths;
	HANDLE handle;
	BYTE buffer[sizeof(USB_NODE_CONNECTION_INFORMATION_EX) + 32 * sizeof(USB_PIPE_INFO)] = {0};
	PUSB_NODE_CONNECTION_INFORMATION_EX info = (PUSB_NODE_CONNECTION_INFORMATION_EX)buffer;
	USB_NODE_CONNECTION_INFORMATION_EX_V2 info_v2 = {0};
	DWORD returned;
	UCHAR speed = USB_SPEED_UNKNOWN;

	if (CM_Locate_DevNodeA(&device, (DEVINSTID_A)id_inst, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
	    CM_Get_Parent(&hub, device, 0) != CR_SUCCESS ||
	    CM_Get_DevNode_Registry_PropertyA(device, CM_DRP_ADDRESS, &type, &port, &size, 0) != CR_SUCCESS ||
	    type != REG_DWORD || port == 0 ||
	    CM_Get_Device_IDA(hub, hub_id, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS ||
	    CM_Get_Device_Interface_List_SizeA(&chars, (LPGUID)&GUID_DEVINTERFACE_USB_HUB, hub_id,
	                                      CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || chars <= 1)
		return speed;
	paths = malloc(chars);
	if (paths == NULL)
		return speed;
	if (CM_Get_Device_Interface_ListA((LPGUID)&GUID_DEVINTERFACE_USB_HUB, hub_id, paths, chars,
	                                 CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) {
		free(paths);
		return speed;
	}
	handle = CreateFileA(paths, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
	free(paths);
	if (handle == INVALID_HANDLE_VALUE)
		return speed;
	info->ConnectionIndex = port;
	if (DeviceIoControl(handle, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX, buffer, sizeof(buffer),
	                    buffer, sizeof(buffer), &returned, NULL) &&
	    info->ConnectionStatus == DeviceConnected &&
	    info->DeviceDescriptor.idVendor == vendor && info->DeviceDescriptor.idProduct == product) {
		switch (info->Speed) {
		case UsbLowSpeed: speed = USB_SPEED_LOW; break;
		case UsbFullSpeed: speed = USB_SPEED_FULL; break;
		case UsbHighSpeed: speed = USB_SPEED_HIGH; break;
		}
		info_v2.ConnectionIndex = port;
		info_v2.Length = sizeof(info_v2);
		info_v2.SupportedUsbProtocols.Usb300 = 1;
		if (DeviceIoControl(handle, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX_V2, &info_v2, sizeof(info_v2),
		                    &info_v2, sizeof(info_v2), &returned, NULL)) {
			if (info_v2.Flags.DeviceIsOperatingAtSuperSpeedPlusOrHigher)
				speed = USB_SPEED_SUPER_PLUS;
			else if (info_v2.Flags.DeviceIsOperatingAtSuperSpeedOrHigher)
				speed = USB_SPEED_SUPER;
		}
	}
	CloseHandle(handle);
	return speed;
}

static int
open_stub_device(devno_t devno, const char *devpath, const char *id_inst, struct usbip_usb_device *pudev, HANDLE *phdev, BOOL exporting)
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
	pudev->speed = get_link_speed(id_inst, devinfo.vendor, devinfo.product);
	if (pudev->speed == USB_SPEED_UNKNOWN) {
		dbg("busid %s: hub speed query failed, descriptor fallback %u", pudev->busid, devinfo.speed);
		pudev->speed = devinfo.speed;
	}
	else
		dbg("busid %s: physical hub link speed %u", pudev->busid, pudev->speed);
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
	ret = open_stub_device(devno, devpath, id_inst, pudev, &hdev, FALSE);
	free(id_inst);
	free(devpath);
	if (ret < 0)
		return FALSE;
	CloseHandle(hdev);
	return TRUE;
}

int
open_stub_dev(devno_t devno, struct usbip_usb_device *pudev, HANDLE *phdev)
{
	char	*id_inst = NULL;
	char	*devpath = get_devpath_from_devno(devno, &id_inst);
	int	ret = open_stub_device(devno, devpath, id_inst, pudev, phdev, TRUE);

	free(devpath);
	free(id_inst);
	return ret;
}
