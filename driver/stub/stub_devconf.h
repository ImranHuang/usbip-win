#pragma once

#include <ntddk.h>
#include <usbspec.h>

#include "devconf.h"

#define INFO_INTF_SIZE(info_intf)	(FIELD_OFFSET(USBD_INTERFACE_INFORMATION, Pipes) + (info_intf)->NumberOfPipes * sizeof(USBD_PIPE_INFORMATION))

typedef struct {
	UCHAR	bConfigurationValue;
	UCHAR	bNumInterfaces;
	USBD_CONFIGURATION_HANDLE	hConf;
	PUSB_CONFIGURATION_DESCRIPTOR	dsc_conf;
	PUSBD_INTERFACE_INFORMATION	infos_intf[1];
} devconf_t;

devconf_t *create_devconf(PUSB_CONFIGURATION_DESCRIPTOR dsc_conf, USBD_CONFIGURATION_HANDLE hconf, PUSBD_INTERFACE_LIST_ENTRY pintf_list);
void free_devconf(devconf_t *devconf);
BOOLEAN update_devconf(devconf_t *devconf, PUSBD_INTERFACE_INFORMATION info_intf);
PUSBD_PIPE_INFORMATION get_info_pipe(devconf_t *devconf, UCHAR epaddr);

#ifdef DBG
const char *dbg_info_intf(PUSBD_INTERFACE_INFORMATION info_intf);
const char *dbg_info_pipe(PUSBD_PIPE_INFORMATION info_pipe);
#endif
