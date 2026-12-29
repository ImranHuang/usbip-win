/* libusb-win32, Generic Windows USB Library
* Copyright (c) 2010 Travis Robinson <libusbdotnet@gmail.com>
* Copyright (c) 2002-2005 Stephan Meyer <ste_meyer@web.de>
*
* This program is free software; you can redistribute it and/or modify
* it under the terms of the GNU General Public License as published by
* the Free Software Foundation; either version 2 of the License, or
* (at your option) any later version.
*
* This program is distributed in the hope that it will be useful,
* but WITHOUT ANY WARRANTY; without even the implied warranty of
* MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
* GNU General Public License for more details.
*
* You should have received a copy of the GNU General Public License
* along with this program; if not, write to the Free Software
* Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
*/

#include "stub_driver.h"
#include "stub_dbg.h"
#include "stub_irp.h"
#include "usbip_stub_api.h"
#include "usbip_proto.h"

#include "stub_usbd.h"
#include "stub_devconf.h"
#include "usb_util.h"

static UCHAR
get_speed_from_bcdUSB(USHORT bcdUSB)
{
	if (bcdUSB == 0x0100 || bcdUSB == 0x0110 ||
	    (bcdUSB >= 0x0200 && bcdUSB < 0x0400))
		return (UCHAR)get_usb_speed(bcdUSB);
	return USB_SPEED_UNKNOWN;
}

static NTSTATUS
process_get_devinfo(usbip_stub_dev_t *devstub, IRP *irp)
{
	PIO_STACK_LOCATION	irpStack;
	ULONG	outlen;
	NTSTATUS	status = STATUS_SUCCESS;

	irpStack = IoGetCurrentIrpStackLocation(irp);

	outlen = irpStack->Parameters.DeviceIoControl.OutputBufferLength;
	irp->IoStatus.Information = 0;
	if (!devstub->is_started)
		status = STATUS_DEVICE_NOT_READY;
	else if (outlen < sizeof(ioctl_usbip_stub_devinfo_t))
		status = STATUS_INVALID_PARAMETER;
	else {
		USB_DEVICE_DESCRIPTOR	desc;

		if (get_usb_device_desc(devstub, &desc)) {
			ioctl_usbip_stub_devinfo_t	*devinfo;

			devinfo = (ioctl_usbip_stub_devinfo_t *)irp->AssociatedIrp.SystemBuffer;
			devinfo->vendor = desc.idVendor;
			devinfo->product = desc.idProduct;
			devinfo->speed = get_speed_from_bcdUSB(desc.bcdUSB);
			devinfo->class = desc.bDeviceClass;
			devinfo->subclass = desc.bDeviceSubClass;
			devinfo->protocol = desc.bDeviceProtocol;
			irp->IoStatus.Information = sizeof(ioctl_usbip_stub_devinfo_t);
		}
		else {
			status = STATUS_UNSUCCESSFUL;
		}
	}

	irp->IoStatus.Status = status;
	IoCompleteRequest(irp, IO_NO_INCREMENT);
	return status;
}

static NTSTATUS
process_export(usbip_stub_dev_t *devstub, IRP *irp)
{
	if (!devstub->is_started) {
		irp->IoStatus.Status = STATUS_DEVICE_NOT_READY;
		irp->IoStatus.Information = 0;
		IoCompleteRequest(irp, IO_NO_INCREMENT);
		return STATUS_DEVICE_NOT_READY;
	}

	DBGI(DBG_IOCTL, "exporting: %s\n", dbg_devstub(devstub));
	devstub->string_length = 0;

	irp->IoStatus.Status = STATUS_SUCCESS;
	IoCompleteRequest(irp, IO_NO_INCREMENT);

	DBGI(DBG_IOCTL, "exported: %s\n", dbg_devstub(devstub));

	return STATUS_SUCCESS;
}

NTSTATUS
stub_dispatch_ioctl(usbip_stub_dev_t *devstub, IRP *irp)
{
	PIO_STACK_LOCATION	irpStack;
	ULONG			ioctl_code;

	irpStack = IoGetCurrentIrpStackLocation(irp);
	ioctl_code = irpStack->Parameters.DeviceIoControl.IoControlCode;

	DBGI(DBG_IOCTL, "dispatch_ioctl: code: %s\n", dbg_stub_ioctl_code(ioctl_code));

	switch (ioctl_code) {
	case IOCTL_USBIP_STUB_GET_DEVINFO:
		return process_get_devinfo(devstub, irp);
	case IOCTL_USBIP_STUB_EXPORT:
		return process_export(devstub, irp);
	case IOCTL_USBIP_STUB_GET_BUILD:
		if (irpStack->Parameters.DeviceIoControl.OutputBufferLength < sizeof(ULONG))
			return complete_irp(irp, STATUS_BUFFER_TOO_SMALL, 0);
		*(ULONG *)irp->AssociatedIrp.SystemBuffer = USBIP_STUB_BUILD_ID;
		return complete_irp(irp, STATUS_SUCCESS, sizeof(ULONG));
	default:
		return pass_irp_down(devstub, irp, NULL, NULL);
	}
}
