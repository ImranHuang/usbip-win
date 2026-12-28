#include "vhci_driver.h"

#include "usbip_proto.h"
#include "vhci_urbr.h"

NTSTATUS
fetch_urbr_bulk_or_interrupt(PURB urb, struct usbip_header *hdr)
{
	struct _URB_BULK_OR_INTERRUPT_TRANSFER	*urb_bi = &urb->UrbBulkOrInterruptTransfer;
	LONG	length = hdr->u.ret_submit.actual_length;

	if (length < 0 || (ULONG)length > urb_bi->TransferBufferLength)
		return STATUS_INVALID_PARAMETER;

	if (IS_TRANSFER_FLAGS_IN(urb_bi->TransferFlags)) {
		NTSTATUS	status;
		status = copy_to_transfer_buffer(urb_bi->TransferBuffer, urb_bi->TransferBufferMDL,
			urb_bi->TransferBufferLength, hdr + 1, hdr->u.ret_submit.actual_length);
		if (status == STATUS_SUCCESS)
			urb_bi->TransferBufferLength = hdr->u.ret_submit.actual_length;
		return status;
	}
	urb_bi->TransferBufferLength = (ULONG)length;
	return STATUS_SUCCESS;
}
