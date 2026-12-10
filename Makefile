# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Stanford Research Systems, Inc.
CROSS  ?= arm-none-eabi-
HOSTCC ?= cc
BOARD  ?= boards/dk
DIRS   := src drivers utils libc
GCC_INC := $(shell $(CROSS)gcc -print-file-name=include)
HDR     := $(wildcard $(addsuffix /*.h,$(DIRS))) $(wildcard libc/sys/*.h)
SRC     := $(filter-out drivers/syscalls.c,$(wildcard $(addsuffix /*.c,$(DIRS))))
OBJ     := $(patsubst %.c,build/%.o,$(SRC)) \
	$(patsubst %.S,build/%.o,$(wildcard libc/*.S)) \
	$(patsubst $(BOARD)/%.c,build/board/%.o,$(wildcard $(BOARD)/*.c))

CFLAGS = \
	 -I$(BOARD) -nostdinc -isystem $(GCC_INC) -Ilibc \
	 -Idrivers -Isrc -Iutils \
	 -std=c99 -Wall -Wextra -Wpedantic -Wshadow -Wundef \
	 -Wmissing-prototypes -Wpointer-arith -Wfloat-equal \
	 -g3 -Os -MMD -MP \
	 -mcpu=cortex-a7 -march=armv7ve \
	 -mfpu=neon-vfpv4 -mfloat-abi=hard -mlittle-endian \
	 -fdata-sections -ffunction-sections \
	 -ffreestanding -fno-common -nostartfiles \
	 -fno-stack-protector -fno-pie \

LFLAGS = \
	 -Wl,--gc-sections \
	 -Wl,-Map,build/main.map,--cref \
	 -mcpu=cortex-a7 -march=armv7ve -mfpu=neon-vfpv4 \
	 -mlittle-endian -mfloat-abi=hard \
	 -nostdlib -static -no-pie \
	 -ffreestanding \
	 -Wl,--print-memory-usage \

# Build recipes

build/sdcard.img: build/main.stm32 build/blink.bin build/sdimage
	build/sdimage $@ $< --partition build/blink.bin

build/main.elf: $(OBJ) build/src/handoff.o
	$(CROSS)gcc $(LFLAGS) -T src/sysram.ld -o $@ $^ -lgcc

build/blink.elf: build/utils/printf.o build/test/startup.o build/test/blink.o \
		build/libc/string.o
	$(CROSS)gcc $(LFLAGS) -T test/blink.ld -o $@ $^ -lgcc

build/%.o: %.c
	mkdir -p $(dir $@)
	$(CROSS)gcc -c $(CPPFLAGS) $(CFLAGS) $(CFLAGS_EXTRA) $< -o $@

build/board/%.o: $(BOARD)/%.c
	mkdir -p $(dir $@)
	$(CROSS)gcc -c $(CPPFLAGS) $(CFLAGS) $(CFLAGS_EXTRA) $< -o $@

build/%.o: %.S
	mkdir -p $(dir $@)
	$(CROSS)gcc -c $(CPPFLAGS) $(CFLAGS) $(CFLAGS_EXTRA) $< -o $@

%.bin: %.elf
	$(CROSS)objcopy -O binary $< $@

%.stm32: %.bin build/stm32_header
	build/stm32_header $*.elf .RESET $< $@

build/%: scripts/%.c
	@mkdir -p $(@D)
	$(HOSTCC) -std=c99 -Wall -Wextra -Wpedantic -O2 -Isrc -o $@ $<

build/nandimage: src/sha256.h src/nand_pt.h

# Static code analysis

check: done

format:
	grep -rlP '\r' --include='*.[chSs]' --include='*.py' --include='*.md' \
		--include='Makefile' --include='*.ld' --include='*.tsv' . \
		&& { echo "CRLF line endings found (see above)"; exit 1; } || true
	git ls-files \
		| xargs grep -P -n '[^\x00-\x7F]' 2>/dev/null \
		&& { echo "Non-ASCII characters found (see above)"; exit 1; } || true
	clang-format --dry-run -Werror $(wildcard */*.[ch] boards/*/*.h)

tidy:
	mkdir -p build
	bear --output build/compile_commands.json -- $(MAKE) -B $(TARGET)
	run-clang-tidy -j$(shell nproc) -p build $(wildcard src/*.c libc/*.c)

cppcheck:
	mkdir -p build/cppcheck
	cppcheck -j$(shell nproc) --cppcheck-build-dir=build/cppcheck \
	--enable=all --inconclusive --std=c99 --force --quiet \
	--error-exitcode=1 --check-level=exhaustive -Ilibc -I$(BOARD) \
	--suppress=missingInclude --suppress=missingIncludeSystem \
	'--suppress=*:drivers/*' '--suppress=*:utils/printf.c' src utils drivers libc \
	$(BOARD)

inclusions: $(INC_SRCS) scripts/inclusions.py
	mkdir -p build
	python3 scripts/inclusions.py $(wildcard src/*.[ch]) > build/incl.dot; \
	PYTHON_EXIT=$$? ; \
	dot -Tpdf build/incl.dot -o build/incl.pdf ; \
	exit $$PYTHON_EXIT

done: format cppcheck tidy inclusions
	@echo "\033[1;32mSUCCESS\033[0m: All checks passed."

# General

.PHONY: clean check format tidy cppcheck inclusions term install destroy

clean:
	rm -rf build

term:
	picocom -b 115200 $(PORT)

install: build/main.stm32 build/uart_boot
	build/uart_boot $(PORT) $<

destroy: build/sdcard.img
	dd if=build/sdcard.img of=$(DRIVE)

-include $(OBJ:.o=.d)
