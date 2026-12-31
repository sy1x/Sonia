BUILD ?= build
LLVM ?= /opt/homebrew/opt/llvm/bin
CC := $(if $(wildcard $(LLVM)/clang),$(LLVM)/clang,clang)
LD := ld.lld
PYTHON := python3
SERIAL ?= stdio
QEMU ?= qemu-system-x86_64
FIRMWARE ?= /opt/homebrew/share/qemu/edk2-x86_64-code.fd

VARS ?= $(dir $(FIRMWARE))edk2-i386-vars.fd

TARGET := --target=x86_64-unknown-none-elf -mcmodel=kernel -mno-red-zone -mgeneral-regs-only
FLAGS := $(TARGET) -ffreestanding -fno-stack-protector -fno-pic -fno-asynchronous-unwind-tables \
         -std=c17 -O2 -Wframe-larger-than=2048 -Wvla -Wall -Wextra -Werror -Iinclude -Ikernel/include -Ivendor/limine -Ivendor/font8x8
# Required modules must produce a build error if their source is missing.
SOURCES := kernel/arch/x86_64/ata.c \
           kernel/arch/x86_64/exceptions.c \
           kernel/arch/x86_64/keyboard.c \
           kernel/arch/x86_64/paging.c \
           kernel/arch/x86_64/power.c \
           kernel/arch/x86_64/video.c \
           kernel/arch/x86_64/serial.c \
           kernel/boot/limine.c \
           kernel/console/settings.c \
           kernel/console/terminal.c \
           kernel/fs/volume.c \
           kernel/fs/ramfs.c \
           kernel/main.c \
           kernel/mm/heap.c \
           kernel/mm/pages.c \
           kernel/process/elf.c \
           kernel/process/foreground.c \
           shell/shell.c
ifdef STORAGE_TEST
SOURCES += tests/storage.c
CPPFLAGS += -DTEST_STORAGE
endif
ifdef CASE
SOURCES += tests/memory.c
CPPFLAGS += -DTEST_CASE=$(CASE)
endif
OBJECTS := $(SOURCES:%.c=$(BUILD)/%.o) $(BUILD)/kernel/arch/x86_64/entry.o
IMAGE := $(BUILD)/sonia.img
VM := $(QEMU) -machine pc -vga std -accel tcg -cpu max -m 128M \
      -drive if=pflash,format=raw,readonly=on,file="$(FIRMWARE)" \
      -drive if=pflash,format=raw,snapshot=on,file="$(VARS)" \
      -drive file=$(IMAGE),format=raw,if=ide,snapshot=on -nic none -no-reboot

.PHONY: all run clean test reproducible
all: $(IMAGE)

$(BUILD)/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(FLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/%.o: %.S Makefile
	@mkdir -p $(@D)
	$(CC) $(TARGET) -c $< -o $@

$(BUILD)/sonia.elf: $(OBJECTS) boot/kernel.ld
	$(LD) -nostdlib -static -z max-page-size=4096 -T boot/kernel.ld $(OBJECTS) -o $@

APPS := $(addprefix $(BUILD)/apps/,editor files compiler browser options)
APP_FLAGS := --target=x86_64-unknown-none-elf -mgeneral-regs-only -ffreestanding \
             -fno-stack-protector -fno-pic -std=c17 -O2 -Wall -Wextra -Werror -Iinclude

$(BUILD)/apps/%.o: apps/%.c Makefile
	@mkdir -p $(@D)
	$(CC) $(APP_FLAGS) -MMD -MP -c $< -o $@

$(BUILD)/apps/start.o: apps/start.S include/sonia/abi.h Makefile
	@mkdir -p $(@D)
	$(CC) $(TARGET) -Iinclude -c $< -o $@

$(BUILD)/apps/editor $(BUILD)/apps/compiler: $(BUILD)/apps/document.o

$(APPS): %: %.o $(BUILD)/apps/ui.o $(BUILD)/apps/start.o
	$(LD) -nostdlib -static -z max-page-size=4096 $^ -o $@

-include $(APPS:=.d) $(BUILD)/apps/ui.d $(BUILD)/apps/document.d

MODULES ?=
# The memory diagnostics exercise an untouched heap before module publication.
BOOT_TOOLS := $(if $(CASE),,$(APPS))
BOOT_PROGRAMS := $(if $(CASE),,$(MODULES))
TOOL_ARGS := $(foreach app,$(BOOT_TOOLS),--tool $(app))
# Removing a module changes the image even if every remaining input is older.
$(IMAGE): $(BUILD)/sonia.elf vendor/limine/BOOTX64.EFI boot/limine.conf tools/image.py $(BOOT_TOOLS) $(BOOT_PROGRAMS) FORCE
	$(PYTHON) tools/image.py $(TOOL_ARGS) -- $< $@ $(BOOT_PROGRAMS)

run: $(IMAGE)
	$(PYTHON) tools/volume.py .sonia/user.img
	$(subst -no-reboot,,$(VM)) -drive file=.sonia/user.img,format=raw,if=none,id=userdisk \
	      -device ide-hd,drive=userdisk,bus=ide.1,unit=0,serial=SONIA-USER -serial $(SERIAL)

reproducible: $(IMAGE)
	$(MAKE) -B BUILD=$(BUILD)/rebuild all
	cmp $(IMAGE) $(BUILD)/rebuild/sonia.img

clean:
	rm -rf build

-include $(OBJECTS:.o=.d)

test: $(IMAGE) $(BUILD)/unit
	$(BUILD)/unit
	$(MAKE) apps-test
	$(MAKE) editing-test
	$(MAKE) copy-test
	$(MAKE) process-test
	$(MAKE) storage-test
	$(MAKE) allocation-test
	$(MAKE) read-recovery-test
	$(MAKE) metadata-test
	$(MAKE) memory-test

.PHONY: storage-test apps-test editing-test copy-test allocation-test metadata-test read-recovery-test
read-recovery-test: $(IMAGE)
	$(PYTHON) tests/storage.py $(BUILD) read-recovery $(VM)

metadata-test: $(IMAGE)
	$(PYTHON) tests/storage.py $(BUILD) metadata $(VM)

allocation-test: $(IMAGE)
	$(PYTHON) tests/storage.py $(BUILD) allocation $(VM)

copy-test: $(IMAGE)
	$(PYTHON) tests/storage.py $(BUILD) copy $(VM)

editing-test: $(IMAGE)
	$(PYTHON) tests/storage.py $(BUILD) editing $(VM)

apps-test: $(IMAGE)
	$(PYTHON) tests/storage.py $(BUILD) apps $(VM)

storage-test: $(IMAGE)
	$(MAKE) BUILD=$(BUILD)/storage STORAGE_TEST=1 all
	$(PYTHON) tests/storage.py $(BUILD) storage $(VM)

.PHONY: fault-test memory-test
CASES := 1 2 3 4 5 6 7 8 9 10 11
memory-test: $(addprefix memory-case-,$(CASES))

memory-case-%: FORCE
	$(MAKE) BUILD=$(BUILD)/fault-$* CASE=$* fault-test

.PHONY: FORCE
FORCE:

fault-test: $(IMAGE)
	$(PYTHON) tests/boot.py $(BUILD) $(CASE) $(VM)

HOSTCC ?= clang
$(BUILD)/unit: tests/unit.c kernel/mm/heap.c kernel/mm/pages.c kernel/fs/ramfs.c kernel/fs/volume.c kernel/fs/internal.h kernel/console/terminal.c $(wildcard kernel/include/*.h) vendor/font8x8/font8x8_basic.h Makefile
	@mkdir -p $(@D)
	$(HOSTCC) -std=c17 -Wall -Wextra -Werror -Ikernel/include -Ivendor/font8x8 $(filter %.c,$^) -o $@

PROC_DIR := $(BUILD)/programs
ENTRIES := kernel readonly guard nx privileged loop key term dropped badstack
FIXTURES := $(addprefix $(PROC_DIR)/,check $(ENTRIES))
INVALID := $(addprefix $(PROC_DIR)/,short machine table dynamic wx outside align entry overlap range huge)

$(PROC_DIR)/fixture.o: tests/process/fixture.S include/sonia/abi.h Makefile
	@mkdir -p $(@D)
	$(CC) $(TARGET) -Iinclude -c $< -o $@

$(FIXTURES): $(PROC_DIR)/fixture.o
	$(LD) -nostdlib -static -z max-page-size=4096 -e $(if $(filter check,$(@F)),_start,$(@F)) $< -o $@

.PHONY: process-test
process-test: $(FIXTURES) $(BUILD)/sonia.elf $(BOOT_TOOLS)
	$(PYTHON) tests/process/images.py $(PROC_DIR)
	$(PYTHON) tools/image.py $(TOOL_ARGS) -- $(BUILD)/sonia.elf $(PROC_DIR)/sonia.img $(FIXTURES) $(INVALID)
	$(PYTHON) tests/boot.py $(PROC_DIR) process $(subst file=$(IMAGE),file=$(PROC_DIR)/sonia.img,$(VM))
