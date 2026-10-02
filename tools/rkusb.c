// SPDX-License-Identifier: GPL-2.0+
/* RC4 MaskROM USB payloads for rkflashtool l (Code471) and L (Code472). */

#include "imagetool.h"
#include "rkcommon.h"

static uint32_t header;

static int rkusb_check_image_type(uint8_t type)
{
	return type == IH_TYPE_RKUSB ? EXIT_SUCCESS : EXIT_FAILURE;
}

static void rkusb_print_header(const void *buf, struct image_tool_params *params)
{
	printf("Image Type:   Rockchip RC4 MaskROM USB (%s)\n", params->imagename);
	printf("Data Size:    %d bytes (USB CRC not included)\n", params->file_size);
}

U_BOOT_IMAGE_TYPE(
	rkusb,
	"Rockchip RC4 MaskROM USB Image support",
	0,
	&header,
	rkcommon_check_usb_params,
	NULL,
	rkusb_print_header,
	rkcommon_set_usb_header,
	NULL,
	rkusb_check_image_type,
	NULL,
	NULL
);
