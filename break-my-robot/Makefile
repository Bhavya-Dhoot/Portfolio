# Break My Robot
#   make qnx        -> QNX SDP 8.0, x86_64 (QEMU).   source ~/qnx800/qnxsdp-env.sh first
#   make qnx ARCH=aarch64le                          (Raspberry Pi 5)
#   make host       -> Linux/POSIX dev build (same logic, no QNX APIs)
ARCH   ?= x86_64
BINS    = supervisor control planner chaos bmrctl
CFLAGS += -O2 -std=gnu11 -Wall -Wextra

all: host

qnx:
	$(MAKE) build OUT=build/qnx-$(ARCH) CC="qcc -Vgcc_nto$(ARCH)" LDLIBS="-lm"

host:
	$(MAKE) build OUT=build/host CC=cc LDLIBS="-lm -lpthread -lrt"

build: $(addprefix $(OUT)/,$(BINS))

$(OUT)/%: src/%.c src/util.c src/bmr.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ src/$*.c src/util.c $(LDLIBS)

clean:
	rm -rf build

.PHONY: all qnx host build clean
