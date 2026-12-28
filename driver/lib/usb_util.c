#include "usb_util.h"

#include "usbip_proto.h"

USHORT
get_usb_speed(USHORT bcdUSB)
{
	/* bcdUSB is a specification revision, not solely 0x0200 or 0x0300. */
	if (bcdUSB >= 0x0200 && bcdUSB < 0x0300)
		return bcdUSB == 0x0250 ? USB_SPEED_WIRELESS : USB_SPEED_HIGH;
	if (bcdUSB >= 0x0300 && bcdUSB < 0x0400)
		return bcdUSB == 0x0300 ? USB_SPEED_SUPER : USB_SPEED_SUPER_PLUS;
	switch (bcdUSB) {
	case 0x0100:
		return USB_SPEED_LOW;
	case 0x0110:
		return USB_SPEED_FULL;
	default:
		return USB_SPEED_LOW;
	}
}
