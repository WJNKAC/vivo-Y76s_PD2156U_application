obj-m := hello.o
KDIR := /data/用户/项目/Kernel/Android-noGKI/vivo_y19_source/src/vivo_y19
all:
	$(MAKE) -C $(KDIR) M=$(PWD) ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- \
		CC=/data/用户/项目/Kernel/Android-GKI/android12-5.10/prebuilts-master/clang/host/linux-x86/clang-r383902/bin/clang-11 \
		LD=/data/用户/项目/Kernel/Android-GKI/android12-5.10/prebuilts-master/clang/host/linux-x86/clang-r383902/bin/ld.lld \
		modules 2>&1 | tail -5
