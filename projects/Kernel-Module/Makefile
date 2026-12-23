obj-m := testko_cfi.o
KDIR ?= /home/laptop/kbuild/linux-4.9.82
all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- KCFLAGS="-Wno-error -w"
clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean
