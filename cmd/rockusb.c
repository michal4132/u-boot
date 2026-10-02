// SPDX-License-Identifier: GPL-2.0+
/*
 * Copyright (C) 2017 Eddie Cai <eddie.cai.linux@gmail.com>
 */

#include <command.h>
#include <console.h>
#include <g_dnl.h>
#include <usb.h>
#include <usb_cdc_acm.h>
#include <asm/arch-rockchip/f_rockusb.h>

/* Strict decimal/0x-hex byte count, limited to the 32-bit command argument. */
static int rockusb_image_size(const char *str, u64 *size)
{
	u64 value = 0;
	unsigned int base = 10, digit;

	if (str[0] == '0' && (str[1] == 'x' || str[1] == 'X')) {
		base = 16;
		str += 2;
	}
	if (!*str)
		return -EINVAL;
	while (*str) {
		if (*str >= '0' && *str <= '9')
			digit = *str - '0';
		else if (*str >= 'a' && *str <= 'f')
			digit = *str - 'a' + 10;
		else if (*str >= 'A' && *str <= 'F')
			digit = *str - 'A' + 10;
		else
			return -EINVAL;
		if (digit >= base)
			return -EINVAL;
		value = value * base + digit;
		if (value > 0xffffffffULL)
			return -ERANGE;
		str++;
	}
	if (!value)
		return -EINVAL;
	*size = value;
	return 0;
}

static int do_rockusb(struct cmd_tbl *cmdtp, int flag, int argc,
		      char *const argv[])
{
	int controller_index, dev_index;
	char *usb_controller;
	struct udevice *udc;
	char *devtype;
	char *devnum;
	int ret;
	int acm = 0;
	bool mtd_stream = argc == 5;
	u64 image_bytes;

	if (argc != 4 && argc != 5)
		return CMD_RET_USAGE;

	usb_controller = argv[1];
	controller_index = simple_strtoul(usb_controller, NULL, 0);

	if (argc >= 4) {
		devtype = argv[2];
		devnum  = argv[3];
	} else {
		return CMD_RET_USAGE;
	}
	if (mtd_stream) {
		if (strcmp(devtype, "mtd") || rockusb_image_size(argv[4], &image_bytes))
			return CMD_RET_USAGE;
		ret = rockusb_mtd_dev_init(devnum, image_bytes);
	} else {
		dev_index = simple_strtoul(devnum, NULL, 0);
		ret = rockusb_dev_init(devtype, dev_index);
	}
	if (ret) {
		printf("Rockusb initialization failed: %d\n", ret);
		return CMD_RET_FAILURE;
	}
	if (IS_ENABLED(CONFIG_USB_FUNCTION_ACM))
		acm = usb_acm_suspend();

	ret = udc_device_get_by_index(controller_index, &udc);
	if (ret) {
		printf("USB init failed: %d\n", ret);
		ret = CMD_RET_FAILURE;
		goto resume;
	}

	g_dnl_clear_detach();
	ret = g_dnl_register("usb_dnl_rockusb");
	if (ret)
		goto put;

	if (!g_dnl_board_usb_cable_connected()) {
		puts("\rUSB cable not detected, Command exit.\n");
		ret = CMD_RET_FAILURE;
		goto exit;
	}

	while (1) {
		if (mtd_stream && rockusb_mtd_result() != -EINPROGRESS)
			break;
		if (g_dnl_detach())
			break;
		if (ctrlc())
			break;
		dm_usb_gadget_handle_interrupts(udc);
	}
	ret = mtd_stream && rockusb_mtd_result() ? CMD_RET_FAILURE : CMD_RET_SUCCESS;

exit:
	g_dnl_unregister();
	g_dnl_clear_detach();
put:
	udc_device_put(udc);
resume:
	if (IS_ENABLED(CONFIG_USB_FUNCTION_ACM) && acm && usb_acm_resume())
		ret = CMD_RET_FAILURE;
	if (mtd_stream) {
		if (ret)
			printf("Rockusb MTD: FAILED (%d)\n", rockusb_mtd_result());
		else
			puts("Rockusb MTD: COMPLETE\n");
	}
	rockusb_dev_cleanup();

	return ret;
}

U_BOOT_CMD(rockusb, 5, 1, do_rockusb,
	   "use the rockusb protocol",
	   "<USB_controller> <devtype> <dev[:part]>  e.g. rockusb 0 mmc 0\n"
	   "rockusb <USB_controller> mtd <partition-name> <image-bytes>\n"
	   "  Sequential full-eraseblock image, starts at LBA 0; pre-erase unused tail.\n"
);
