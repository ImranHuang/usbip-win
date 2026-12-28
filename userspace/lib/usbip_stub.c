#include "usbip_setupdi.h"
#include "usbip_stub.h"
#include "usbip_util.h"
#include "usbip_common.h"

#include <stdlib.h>
#include <stdio.h>
#include <newdev.h>
#include <cfgmgr32.h>
#include <cfg.h>

#pragma comment(lib, "cfgmgr32.lib")

char *get_dev_property(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data, DWORD prop);

BOOL build_cat(const char *path, const char *catname, const char *hwid);
int sign_file(LPCSTR subject, LPCSTR fpath);

BOOL
is_service_usbip_stub(HDEVINFO dev_info, SP_DEVINFO_DATA *dev_info_data)
{
	char	*svcname;
	BOOL	res;

	svcname = get_dev_property(dev_info, dev_info_data, SPDRP_SERVICE);
	if (svcname == NULL)
		return FALSE;
	res = _stricmp(svcname, STUB_DRIVER_SVCNAME) == 0 ? TRUE: FALSE;
	free(svcname);
	return res;
}

static BOOL
copy_file(const char *fname, const char *path_drvpkg)
{
	char	*path_src, *path_dst;
	char	*path_mod;
	BOOL	res;

	path_mod = get_module_dir();
	if (path_mod == NULL) {
		return FALSE;
	}
	asprintf(&path_src, "%s\\%s", path_mod, fname);
	free(path_mod);
	asprintf(&path_dst, "%s\\%s", path_drvpkg, fname);

	res = CopyFile(path_src, path_dst, TRUE);
	if (!res)
		err("failed to copy %s: 0x%lx", path_src, GetLastError());
	free(path_src);
	free(path_dst);
	return res;
}

static BOOL
translate_inf(const char *id_hw, FILE *in, FILE *out)
{
	char	buf[4096];
	char	*line;
	BOOL	translated = FALSE;

	while ((line = fgets(buf, 4096, in))) {
		char	*mark;

		mark = strstr(line, "%hwid%");
		if (mark) {
			if (fwrite(line, 1, mark - line, out) != (size_t)(mark - line) ||
			    fputs(id_hw, out) == EOF || fputs(mark + strlen("%hwid%"), out) == EOF)
				return FALSE;
			translated = TRUE;
		}
		else if (fputs(line, out) == EOF)
			return FALSE;
	}
	return translated && !ferror(in);
}

static BOOL
copy_stub_inf(const char *id_hw, const char *path_drvpkg)
{
	char	*path_inx, *path_dst;
	char	*path_mod;
	FILE	*in, *out;
	errno_t	err;
	BOOL	res;

	path_mod = get_module_dir();
	if (path_mod == NULL)
		return FALSE;
	asprintf(&path_inx, "%s\\usbip_stub.inx", path_mod);
	free(path_mod);

	err = fopen_s(&in, path_inx, "r");
	free(path_inx);
	if (err != 0) {
		return FALSE;
	}
	asprintf(&path_dst, "%s\\usbip_stub.inf", path_drvpkg);
	err = fopen_s(&out, path_dst, "w");
	free(path_dst);
	if (err != 0) {
		fclose(in);
		return FALSE;
	}

	res = translate_inf(id_hw, in, out);
	fclose(in);
	if (fclose(out) != 0)
		res = FALSE;
	return res;
}

static void
remove_dir_all(const char *path_dir)
{
	char	*fpat;
	WIN32_FIND_DATA	wfd;
	HANDLE	hfs;

	asprintf(&fpat, "%s\\*", path_dir);
	hfs = FindFirstFile(fpat, &wfd);
	free(fpat);
	if (hfs != INVALID_HANDLE_VALUE) {
		do {
			if (*wfd.cFileName != '.') {
				char	*fpath;
				asprintf(&fpath, "%s\\%s", path_dir, wfd.cFileName);
				DeleteFile(fpath);
				free(fpath);
			}
		} while (FindNextFile(hfs, &wfd));

		FindClose(hfs);
	}
	RemoveDirectory(path_dir);
}

static BOOL
get_temp_drvpkg_path(char path_drvpkg[])
{
	char	tempdir[MAX_PATH + 1];

	if (GetTempPath(MAX_PATH + 1, tempdir) == 0)
		return FALSE;
	if (GetTempFileName(tempdir, "stub", 0, path_drvpkg) > 0) {
		DeleteFile(path_drvpkg);
		if (CreateDirectory(path_drvpkg, NULL))
			return TRUE;
	}
	else
		DeleteFile(path_drvpkg);
	return FALSE;
}

static int
apply_stub_fdo(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data)
{
	char	path_drvpkg[MAX_PATH + 1];
	char	*id_hw, *path_cat;
	char	*path_inf;
	BOOL	reboot_required = FALSE;
	int	ret;

	id_hw = get_id_hw(dev_info, pdev_info_data);
	if (id_hw == NULL)
		return ERR_GENERAL;
	if (!get_temp_drvpkg_path(path_drvpkg)) {
		free(id_hw);
		return ERR_GENERAL;
	}
	if (!copy_file("usbip_stub.sys", path_drvpkg) || !copy_stub_inf(id_hw, path_drvpkg)) {
		err("cannot prepare stub driver package (usbip_stub.sys / usbip_stub.inx)");
		remove_dir_all(path_drvpkg);
		free(id_hw);
		return ERR_GENERAL;
	}

	if (!build_cat(path_drvpkg, "usbip_stub.cat", id_hw)) {
		remove_dir_all(path_drvpkg);
		free(id_hw);
		return ERR_GENERAL;
	}

	asprintf(&path_cat, "%s\\usbip_stub.cat", path_drvpkg);
	if ((ret = sign_file("USBIP Test", path_cat)) < 0) {
		remove_dir_all(path_drvpkg);
		free(path_cat);
		free(id_hw);
		if (ret == ERR_NOTEXIST)
			return ERR_CERTIFICATE;
		return ERR_GENERAL;
	}

	free(path_cat);

	/* update driver */
	asprintf(&path_inf, "%s\\usbip_stub.inf", path_drvpkg);
	if (!UpdateDriverForPlugAndPlayDevicesA(NULL, id_hw, path_inf, INSTALLFLAG_NONINTERACTIVE | INSTALLFLAG_FORCE, &reboot_required)) {
		DWORD	err = GetLastError();
		dbg("failed to update driver %s ; %s ; errorcode: 0x%lx", path_inf, id_hw, err);
		free(path_inf);
		free(id_hw);
		remove_dir_all(path_drvpkg);
		if (err == 0xe0000242) {
			/* USBIP Test certificate is not installed at trusted publisher */
			return ERR_CERTIFICATE;
		}
		return ERR_GENERAL;
	}
	free(path_inf);
	free(id_hw);

	remove_dir_all(path_drvpkg);

	if (reboot_required) {
		err("stub installation requires a Windows restart before sharing the device");
		return ERR_DRIVER;
	}
	return 0;
}

/* Reopen the original instance after installation; the setup class can change. */
static HDEVINFO
open_device_instance(const char *id_inst, PSP_DEVINFO_DATA data)
{
	HDEVINFO	dev_info = SetupDiCreateDeviceInfoList(NULL, NULL);

	if (dev_info == INVALID_HANDLE_VALUE)
		return dev_info;
	data->cbSize = sizeof(*data);
	if (!SetupDiOpenDeviceInfo(dev_info, id_inst, NULL, 0, data)) {
		err("failed to reopen device %s: 0x%lx", id_inst, GetLastError());
		SetupDiDestroyDeviceInfoList(dev_info);
		return INVALID_HANDLE_VALUE;
	}
	return dev_info;
}

static BOOL
installed_stub_matches_package(void)
{
	char	system_dir[MAX_PATH], installed[MAX_PATH];
	char	*dir, *package;
	HANDLE	ha, hb;
	BYTE	a[4096], b[4096];
	DWORD	na, nb;
	UINT	n;
	BOOL	match = FALSE;

	dir = get_module_dir();
	if (dir == NULL)
		return FALSE;
	if (asprintf(&package, "%s\\usbip_stub.sys", dir) < 0) {
		free(dir);
		return FALSE;
	}
	free(dir);
	n = GetSystemDirectoryA(system_dir, sizeof(system_dir));
	if (n == 0 || n >= sizeof(system_dir) ||
	    sprintf_s(installed, sizeof(installed), "%s\\drivers\\usbip_stub.sys", system_dir) < 0) {
		free(package);
		return FALSE;
	}
	ha = CreateFileA(package, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	hb = CreateFileA(installed, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			 NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	free(package);
	if (ha != INVALID_HANDLE_VALUE && hb != INVALID_HANDLE_VALUE) {
		while (ReadFile(ha, a, sizeof(a), &na, NULL) &&
		       ReadFile(hb, b, sizeof(b), &nb, NULL) && na == nb &&
		       memcmp(a, b, na) == 0) {
			if (na == 0) {
				match = TRUE;
				break;
			}
		}
	}
	if (ha != INVALID_HANDLE_VALUE)
		CloseHandle(ha);
	if (hb != INVALID_HANDLE_VALUE)
		CloseHandle(hb);
	return match;
}

static BOOL
verify_binding(const char *id_inst, BOOL expect_stub)
{
	HDEVINFO	dev_info;
	SP_DEVINFO_DATA	data = {0};
	char	*service;
	ULONG	status = 0, problem = 0;
	BOOL	res = FALSE;

	dev_info = open_device_instance(id_inst, &data);
	if (dev_info == INVALID_HANDLE_VALUE)
		return FALSE;
	service = get_dev_property(dev_info, &data, SPDRP_SERVICE);
	if (service == NULL || service[0] == '\0' ||
	    ((_stricmp(service, STUB_DRIVER_SVCNAME) == 0) != expect_stub)) {
		err("device %s has unexpected driver service: %s", id_inst, service ? service : "<unknown>");
		goto out;
	}
	/* PnP may replace the devnode during installation; locate it again. */
	{
		unsigned	retry;
		CONFIGRET	cr = CR_NO_SUCH_DEVNODE;

		for (retry = 0; retry < 20; retry++) {
			cr = CM_Locate_DevNodeA(&data.DevInst, (DEVINSTID_A)id_inst, CM_LOCATE_DEVNODE_NORMAL);
			if (cr == CR_SUCCESS)
				cr = CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0);
			if (cr == CR_SUCCESS && ((status & DN_STARTED) || (status & DN_HAS_PROBLEM)))
				break;
			Sleep(150);
		}
		if (cr != CR_SUCCESS) {
			err("failed to query device state: %s (CR=0x%lx)", id_inst, cr);
			goto out;
		}
	}
	if ((status & DN_HAS_PROBLEM) && problem == CM_PROB_DISABLED) {
		if (!set_device_state(dev_info, &data, DICS_ENABLE) ||
		    CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0) != CR_SUCCESS)
			goto out;
	}
	if (!(status & DN_STARTED) || (status & DN_HAS_PROBLEM)) {
		err("device %s: service %s, status 0x%lx, problem 0x%lx", id_inst, service, status, problem);
		goto out;
	}
	if (expect_stub && !installed_stub_matches_package()) {
		err("installed usbip_stub.sys differs from the current package; unbind old Stub devices and restart Windows before binding again");
		goto out;
	}
	info("device %s: service %s started", id_inst, service);
	res = TRUE;
out:
	free(service);
	SetupDiDestroyDeviceInfoList(dev_info);
	return res;
}

static BOOL
select_native_driver(HDEVINFO dev_info, PSP_DEVINFO_DATA data, PSP_DRVINFO_DATA best)
{
	SP_DRVINFO_DATA		driver;
	SP_DRVINSTALL_PARAMS	install_params;
	DWORD	index, best_rank = MAXDWORD;
	BOOL	found = FALSE;

	for (index = 0;; index++) {
		SP_DRVINFO_DETAIL_DATA	detail = {0};
		LONG	date_cmp;

		memset(&driver, 0, sizeof(driver));
		driver.cbSize = sizeof(driver);
		if (!SetupDiEnumDriverInfo(dev_info, data, SPDIT_COMPATDRIVER, index, &driver)) {
			if (GetLastError() != ERROR_NO_MORE_ITEMS)
				return FALSE;
			break;
		}
		detail.cbSize = sizeof(detail);
		if (!SetupDiGetDriverInfoDetail(dev_info, data, &driver, &detail, sizeof(detail), NULL) &&
		    GetLastError() != ERROR_INSUFFICIENT_BUFFER)
			continue;
		/* Exclude all copies of the project's generated USB/IP INF. */
		if (!_stricmp(driver.Description, "USB/IP STUB") ||
		    !_strnicmp(detail.SectionName, "usbip_stub", strlen("usbip_stub")))
			continue;
		memset(&install_params, 0, sizeof(install_params));
		install_params.cbSize = sizeof(install_params);
		if (!SetupDiGetDriverInstallParams(dev_info, data, &driver, &install_params) ||
		    (install_params.Flags & DNF_BAD_DRIVER))
			continue;
		date_cmp = CompareFileTime(&driver.DriverDate, &best->DriverDate);
		if (!found || install_params.Rank < best_rank ||
		    (install_params.Rank == best_rank &&
		     (date_cmp > 0 || (date_cmp == 0 && driver.DriverVersion > best->DriverVersion)))) {
			*best = driver;
			best_rank = install_params.Rank;
			found = TRUE;
		}
	}
	return found;
}

static BOOL
has_composite_id(HDEVINFO dev_info, PSP_DEVINFO_DATA data)
{
	char	*ids = get_dev_property(dev_info, data, SPDRP_COMPATIBLEIDS);
	char	*id;
	BOOL	found = FALSE;

	for (id = ids; id != NULL && *id != '\0'; id += strlen(id) + 1) {
		if (!_stricmp(id, "USB\\COMPOSITE")) {
			found = TRUE;
			break;
		}
	}
	free(ids);
	return found;
}

/* Recover devices whose backup driver was lost or replaced by another Stub. */
static BOOL
install_native_driver(HDEVINFO dev_info, PSP_DEVINFO_DATA data)
{
	SP_DEVINSTALL_PARAMS	params = {0};
	SP_DRVINFO_DATA		best = {0};
	BOOL	found, reboot = FALSE, res = FALSE;

	params.cbSize = sizeof(params);
	if (!SetupDiGetDeviceInstallParams(dev_info, data, &params))
		return FALSE;
	params.Flags |= DI_QUIETINSTALL;
	params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS | DI_FLAGSEX_SEARCH_PUBLISHED_INFS;
	if (!SetupDiSetDeviceInstallParams(dev_info, data, &params) ||
	    !SetupDiBuildDriverInfoList(dev_info, data, SPDIT_COMPATDRIVER)) {
		err("failed to enumerate compatible installed drivers: 0x%lx", GetLastError());
		return FALSE;
	}
	found = select_native_driver(dev_info, data, &best);
	if (!found && has_composite_id(dev_info, data)) {
		UINT	n;

		/* The current Stub class is System. Explicitly search the inbox
		 * USB composite INF if the general list omitted its native class. */
		SetupDiDestroyDriverInfoList(dev_info, data, SPDIT_COMPATDRIVER);
		params.Flags |= DI_ENUMSINGLEINF;
		n = GetWindowsDirectory(params.DriverPath, _countof(params.DriverPath));
		if (n == 0 || n >= _countof(params.DriverPath) ||
		    strcat_s(params.DriverPath, _countof(params.DriverPath), "\\INF\\usb.inf") != 0 ||
		    !SetupDiSetDeviceInstallParams(dev_info, data, &params) ||
		    !SetupDiBuildDriverInfoList(dev_info, data, SPDIT_COMPATDRIVER)) {
			err("failed to open the Windows USB composite driver list: 0x%lx", GetLastError());
			return FALSE;
		}
		memset(&best, 0, sizeof(best));
		found = select_native_driver(dev_info, data, &best);
	}
	if (!found) {
		err("no compatible non-Stub driver found; install the device's original driver first");
		goto out;
	}

	info("restoring compatible driver: %s (%s)", best.Description, best.ProviderName);
	if (!DiInstallDevice(NULL, dev_info, data, &best, 0, &reboot))
		err("failed to restore compatible driver: 0x%lx", GetLastError());
	else if (reboot)
		err("driver restoration requires a Windows restart before verifying unbind");
	else
		res = TRUE;
out:
	SetupDiDestroyDriverInfoList(dev_info, data, SPDIT_COMPATDRIVER);
	return res;
}

static int
walker_attach(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data, devno_t devno, void *ctx)
{
	devno_t	*pdevno = (devno_t *)ctx;

	if (devno == *pdevno) {
		char	*id_inst = get_id_inst(dev_info, pdev_info_data);
		int	ret;

		if (id_inst == NULL)
			return ERR_GENERAL;
		/* Rebinding an already installed Stub would replace the backup driver. */
		if (is_service_usbip_stub(dev_info, pdev_info_data))
			ret = 0;
		else
			ret = apply_stub_fdo(dev_info, pdev_info_data);
		if (ret == 0)
			ret = verify_binding(id_inst, TRUE) ? 1 : ERR_DRIVER;
		free(id_inst);
		return ret;
	}
	return 0;
}

int
attach_stub_driver(devno_t devno)
{
	int	ret;

	ret = traverse_usbdevs(walker_attach, TRUE, &devno);
	switch (ret) {
	case 0:
		return ERR_NOTEXIST;
	case 1:
		return 0;
	case ERR_CERTIFICATE:
		return ERR_CERTIFICATE;
	default:
		return ERR_GENERAL;
	}
}

static int
walker_detach(HDEVINFO dev_info, PSP_DEVINFO_DATA pdev_info_data, devno_t devno, void *ctx)
{
	devno_t	*pdevno = (devno_t *)ctx;

	if (devno == *pdevno) {
		char	*id_inst;
		HDEVINFO	fresh_info;
		SP_DEVINFO_DATA	fresh_data = {0};
		BOOL	reboot = FALSE, res;

		if (!is_service_usbip_stub(dev_info, pdev_info_data)) {
			err("selected device does not use the USB/IP Stub driver");
			return ERR_NOTEXIST;
		}
		id_inst = get_id_inst(dev_info, pdev_info_data);
		if (id_inst == NULL)
			return ERR_GENERAL;
		if (DiRollbackDriver(dev_info, pdev_info_data, NULL, ROLLBACK_FLAG_NO_UI, &reboot)) {
			if (reboot) {
				err("driver rollback requires a Windows restart");
				free(id_inst);
				return ERR_DRIVER;
			}
		}
		else {
			info("driver rollback unavailable (0x%lx); checking compatible drivers", GetLastError());
		}

		fresh_info = open_device_instance(id_inst, &fresh_data);
		if (fresh_info == INVALID_HANDLE_VALUE) {
			free(id_inst);
			return ERR_DRIVER;
		}
		if (is_service_usbip_stub(fresh_info, &fresh_data))
			res = install_native_driver(fresh_info, &fresh_data);
		else
			res = TRUE;
		SetupDiDestroyDeviceInfoList(fresh_info);
		if (res)
			res = verify_binding(id_inst, FALSE);
		free(id_inst);
		return res ? 1 : ERR_DRIVER;
	}
	return 0;
}

int
detach_stub_driver(devno_t devno)
{
	int	ret;

	ret = traverse_usbdevs(walker_detach, TRUE, &devno);
	if (ret == 1)
		return 0;
	if (ret == 0 || ret == ERR_NOTEXIST)
		return ERR_NOTEXIST;
	return ERR_GENERAL;
}
