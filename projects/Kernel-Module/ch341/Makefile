obj-m := usbserial.o ch341.o
usbserial-y := usb-serial.o generic.o bus.o cfi_stub.o
KDIR ?= /home/laptop/kbuild/linux-4.9.82
all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS="-Wno-error -w -I$(KDIR)/drivers/usb/serial -include $(CURDIR)/idr14.h"
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
