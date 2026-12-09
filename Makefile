# SPDX-License-Identifier: BSD-3-Clause
# Copyright (c) 2026 Jakob Kastelic
DIRS := src drivers utils libc
HDR := $(wildcard $(addsuffix /*.h,$(DIRS))) $(wildcard libc/sys/*.h)
SRC := $(filter-out drivers/syscalls.c,$(wildcard $(addsuffix /*.c,$(DIRS))))
OBJ := $(patsubst %.c,build/%.o,$(SRC)) \
	$(patsubst %.S,build/%.o,$(wildcard libc/*.S))

CROSS   ?= arm-none-eabi-
HOSTCC  ?= cc
GCC_INC := $(shell $(CROSS)gcc -print-file-name=include)
U32_FMT := $(if $(shell $(CROSS)gcc -dM -E -x c /dev/null | grep '__UINT32_TYPE__ long'),-DUINT32_IS_LONG)

CFLAGS = \
	 -nostdinc -isystem $(GCC_INC) -Ilibc \
	 -Idrivers -Isrc -Iutils \
	 -std=c99 -Wall -Wextra -Wpedantic -Wshadow -Wundef \
	 -Wmissing-prototypes -Wpointer-arith -Wfloat-equal \
	 -g3 -Os -MMD -MP \
	 -mcpu=cortex-a7 -march=armv7ve \
	 -mfpu=neon-vfpv4 -mfloat-abi=hard -mlittle-endian \
	 -fdata-sections -ffunction-sections \
	 -ffreestanding -fno-common -nostartfiles \
	 -fno-stack-protector -fno-pie \
	 $(U32_FMT) \

LFLAGS = \
	 -Wl,--gc-sections \
	 -Wl,-Map,build/main.map,--cref \
	 -mcpu=cortex-a7 -march=armv7ve -mfpu=neon-vfpv4 \
	 -mlittle-endian -mfloat-abi=hard \
	 -nostdlib -static -no-pie \
	 -ffreestanding \
	 -Wl,--print-memory-usage \

# Build recipes

build/sdcard.img: build/main.stm32 build/blink.bin
	python3 scripts/sdimage.py $@ $< --partition build/blink.bin

build/main.elf: $(OBJ) build/src/handoff.o
	$(CROSS)gcc $(LFLAGS) -T src/sysram.ld -o $@ $^ -lgcc

build/blink.elf: build/utils/printf.o build/test/startup.o build/test/blink.o \
		build/libc/string.o
	$(CROSS)gcc $(LFLAGS) -T test/blink.ld -o $@ $^ -lgcc

build/%.o: %.c
	mkdir -p $(dir $@)
	$(CROSS)gcc -c $(CPPFLAGS) $(CFLAGS) $(CFLAGS_EXTRA) $< -o $@

build/%.o: %.S
	mkdir -p $(dir $@)
	$(CROSS)gcc -c $(CPPFLAGS) $(CFLAGS) $(CFLAGS_EXTRA) $< -o $@

%.bin: %.elf
	$(CROSS)objcopy -O binary $< $@

%.stm32: %.bin build/stm32_header
	build/stm32_header $*.elf .RESET $< $@

build/stm32_header: scripts/stm32_header.c
	@mkdir -p $(@D)
	$(HOSTCC) -std=c99 -Wall -Wextra -Wpedantic -O2 -o $@ $<

# Static code analysis

check: format cppcheck tidy inclusions done

format:
	grep -rlP '\r' --include='*.[chSs]' --include='*.py' --include='*.md' \
		--include='Makefile' --include='*.ld' --include='*.tsv' . \
		&& { echo "CRLF line endings found (see above)"; exit 1; } || true
	git ls-files \
		| xargs grep -P -n '[^\x00-\x7F]' 2>/dev/null \
		&& { echo "Non-ASCII characters found (see above)"; exit 1; } || true
	clang-format --dry-run -Werror $(wildcard */*.[ch])

tidy:
	make clean
	mkdir -p build
	bear --output build/compile_commands.json -- make \
		 -j$(shell nproc) $(TARGET)
	run-clang-tidy -j$(shell nproc) -p build $(wildcard src/*.c libc/*.c)

cppcheck:
	cppcheck --enable=all --inconclusive --std=c99 --force --quiet \
	--error-exitcode=1 --check-level=exhaustive -Ilibc \
	--suppress=missingInclude --suppress=missingIncludeSystem \
	'--suppress=*:drivers/*' '--suppress=*:utils/printf.c' src utils drivers libc

inclusions: $(INC_SRCS) scripts/inclusions.py
	python3 scripts/inclusions.py $(wildcard src/*.[ch]) > build/incl.dot; \
	PYTHON_EXIT=$$? ; \
	dot -Tpdf build/incl.dot -o build/incl.pdf ; \
	exit $$PYTHON_EXIT

done:
	@echo "\033[1;32mSUCCESS\033[0m: All checks passed."

# General

.PHONY: clean check format tidy cppcheck inclusions term install destroy

clean:
	rm -rf build

term:
	picocom -b 115200 $(PORT)

install: build/main.stm32 build/uart_boot
	build/uart_boot $(PORT) $<

build/uart_boot: scripts/uart_boot.c
	@mkdir -p $(@D)
	$(HOSTCC) -std=c99 -Wall -Wextra -Wpedantic -O2 -o $@ $<

destroy: build/sdcard.img
	dd if=build/sdcard.img of=$(DRIVE)

-include $(OBJ:.o=.d)
