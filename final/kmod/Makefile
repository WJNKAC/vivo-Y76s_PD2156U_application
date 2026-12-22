# 用目标内核的头文件构建 usbttl.ko
#
# KDIR 必须是【与本机运行内核完全一致】的源码/构建目录
# （vermagic = 4.14.186+ SMP preempt mod_unload modversions aarch64）
#
# 推荐：从设备导出 /sys/kernel/kheaders.tar.xz 后解包得到 KDIR
KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

obj-m := usbttl.o

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install:
	adb push usbttl.ko /data/local/tmp/
	adb shell "insmod /data/local/tmp/usbttl.ko"
	adb shell "dmesg | tail -20"

.PHONY: all clean install
