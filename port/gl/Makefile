# Makefile — ghostlock（单二进制多模块）
#
# 交叉编译（默认）：
#   make                     # 产物 build/ghostlock
#   make NDK=/path/to/ndk    # 指定 NDK
#
# 主机自测（只能测 CLI/语法，不能跑利用）：
#   make host                # 用本机 cc 编译，产物 build/ghostlock.host
#
# 说明：
#   · 动态 PIE（禁 -static）—— 设备要求
#   · -O2，写原语与链逻辑不需要额外优化
#   · -Wall -Wextra 常开；警告即视为需要处理

NDK      ?= /home/laptop/tools/android-ndk-r24
API      ?= 24
TOOLCHAIN = $(NDK)/toolchains/llvm/prebuilt/linux-x86_64/bin
CC_TARGET = $(TOOLCHAIN)/aarch64-linux-android$(API)-clang
STRIP_T   = $(TOOLCHAIN)/llvm-strip
OBJDUMP   = $(TOOLCHAIN)/llvm-objdump

# ★注意：不能用 CC ?= ...（make 对 CC 有内置默认值 cc，?= 不会覆盖）
CC_NDK   := $(CC_TARGET)
CC       := $(CC_NDK)
CFLAGS   += -O2 -std=c11 -Wall -Wextra -Wno-unused-parameter \
            -Iinclude
LDFLAGS  += -pthread

SRC_DIR  := src
OBJ_DIR  := build/obj
BIN      := build/ghostlock

SRCS := $(wildcard $(SRC_DIR)/*.c)
OBJS := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))

.PHONY: all clean host check md5

all: $(BIN)

$(BIN): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS)
	@echo "== 产物: $@  ($$(stat -c%s $@) bytes)"
	@md5sum $@

$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

# 主机编译（只用于语法/CLI 自检；gl_write 在主机上无意义）
host:
	@mkdir -p build
	$(CC_HOST) $(CFLAGS) -o build/ghostlock.host $(SRCS) $(LDFLAGS)
	@echo "== 主机产物: build/ghostlock.host"

CC_HOST ?= cc

check:
	$(MAKE) host
	./build/ghostlock.host version
	./build/ghostlock.host --help >/dev/null && echo "== CLI OK"

md5: $(BIN)
	md5sum $(BIN)

clean:
	rm -rf build

# 反汇编核对常量（例如 cap 掩码是否真的编进二进制）
disasm: $(BIN)
	$(OBJDUMP) -d --no-show-raw-insn $(BIN) | grep -A2 -B2 "unsetenv\|execvp" | head -40
