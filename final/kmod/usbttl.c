// SPDX-License-Identifier: GPL-2.0
/*
 * usbttl.c — 最小 USB-TTL 串口驱动（CH340/CH341）
 *
 * 用途：在 vivo Y76s (4.14.186) 上验证「内核模块可编译、可加载」。
 *
 * 这是一个标准的 usb-serial 简单驱动：注册后当插入 CH340 设备时，
 * 内核会自动创建 /dev/ttyUSB0。
 *
 * 关键点：
 *   - 只依赖 usb_serial 子系统导出的符号（usb_serial_register_drivers 等）
 *   - 这些符号的 CRC 必须与目标内核一致 ⇒ 需要目标内核的 Module.symvers
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/usb.h>
#include <linux/tty.h>
#include <linux/usb/serial.h>

#define USBTTL_VENDOR_ID   0x1a86   /* WCH (CH340/CH341) */
#define USBTTL_PRODUCT_ID  0x7523   /* CH340  */
#define USBTTL_PRODUCT_ID2 0x5523   /* CH341  */

static int usbttl_open(struct tty_struct *tty, struct usb_serial_port *port)
{
	/* CH340 不需要额外的 open 动作，交给默认实现 */
	return 0;
}

static const struct usb_device_id usbttl_id_table[] = {
	{ USB_DEVICE(USBTTL_VENDOR_ID, USBTTL_PRODUCT_ID)  },
	{ USB_DEVICE(USBTTL_VENDOR_ID, USBTTL_PRODUCT_ID2) },
	{ }						/* 终止项 */
};
MODULE_DEVICE_TABLE(usb, usbttl_id_table);

static struct usb_serial_driver usbttl_device = {
	.driver = {
		.owner = THIS_MODULE,
		.name  = "usbttl",
	},
	.id_table       = usbttl_id_table,
	.num_ports      = 1,
	.open           = usbttl_open,
};

static struct usb_serial_driver * const serial_drivers[] = {
	&usbttl_device, NULL
};

static int __init usbttl_init(void)
{
	return usb_serial_register_drivers(serial_drivers, "usbttl", usbttl_id_table);
}

static void __exit usbttl_exit(void)
{
	usb_serial_deregister_drivers(serial_drivers);
}

module_init(usbttl_init);
module_exit(usbttl_exit);

MODULE_AUTHOR("GhostLock Y76s port");
MODULE_DESCRIPTION("Minimal USB-TTL (CH340) serial driver for module-load validation");
MODULE_LICENSE("GPL");
MODULE_VERSION("0.1");
