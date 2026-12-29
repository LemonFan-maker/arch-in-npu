CC = aarch64-linux-gnu-gcc
HOST_CC = gcc
RV_CC = clang
RV_LD = ld.lld
RV_OBJCOPY = llvm-objcopy
DTC = dtc
CFLAGS = -O2 -Wall -Wextra -Werror -std=c11 -Iinclude -Ibuild
LDFLAGS = -static
BUILD = build

.PHONY: all clean test-host arch apk apk-test

all: $(BUILD)/mvpu25.dtb $(BUILD)/mvpu_linux $(BUILD)/mvpu_linux_host $(BUILD)/mvpu_rv_probe arch

arch: $(BUILD)/mvpu25_rv64.dtb $(BUILD)/mvpu25_rv64_systemd.dtb $(BUILD)/mvpu-init $(BUILD)/bench_mips $(BUILD)/mvpu_arch $(BUILD)/mvpu_arch_host

$(BUILD)/mvpu-init: guest/mvpu_init.c | $(BUILD)
	$(RV_CC) --target=riscv64 -march=rv64imac -mabi=lp64 -Os -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -nostdlib -fuse-ld=lld -Wl,--build-id=none -static $< -o $@

$(BUILD)/bench_mips: guest/bench_mips.c | $(BUILD)
	$(RV_CC) --target=riscv64 -march=rv64imac -mabi=lp64 -O2 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -nostdlib -fuse-ld=lld -Wl,--build-id=none,--strip-all -static $< -o $@

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/mvpu25.dtb: guest/mvpu25.dts | $(BUILD)
	$(DTC) -I dts -O dtb -o $@ $< -S 1536

$(BUILD)/mvpu25_rv64.dtb: guest/mvpu25_rv64.dts | $(BUILD)
	$(DTC) -I dts -O dtb -o $@ $< -S 2560

$(BUILD)/mvpu25_rv64_systemd.dtb: guest/mvpu25_rv64_systemd.dts | $(BUILD)
	$(DTC) -I dts -O dtb -o $@ $< -S 2560

RV64_CORE_SRCS = src/mvpu_rv64_core.c src/mvpu_rv64_cache.c src/mvpu_rv64_mem.c src/mvpu_rv64_dev.c src/mvpu_rv64_exec.c src/mvpu_rv64_fastmem.c
RV64_CORE_OBJS = $(patsubst src/%.c,$(BUILD)/%.o,$(RV64_CORE_SRCS))
JIT_SRCS = src/mvpu_jit.c src/mvpu_jit_emit.c src/mvpu_jit_compile.c
JIT_OBJS = $(patsubst src/%.c,$(BUILD)/%.o,$(JIT_SRCS))
ARCH_SRCS = src/mvpu_arch.c src/mvpu_arch_io.c src/mvpu_arch_hw.c
ARCH_OBJS = $(patsubst src/%.c,$(BUILD)/%.o,$(ARCH_SRCS))
ISA_OBJS = $(BUILD)/mvpu25_isa.o $(BUILD)/mvpu25_disasm.o

$(BUILD)/mvpu_rv64_%.o: src/mvpu_rv64_%.c src/mvpu_rv64_internal.h include/mvpu_rv64_abi.h include/softfp.h | $(BUILD)
	$(RV_CC) --target=riscv32 -march=rv32imac -mabi=ilp32 -Oz -flto -fvisibility=hidden -msave-restore -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector -fno-jump-tables -Iinclude -Isrc -c $< -o $@

$(BUILD)/mvpu_rv64_fast.o: src/mvpu_rv64_fast.S | $(BUILD)
	$(RV_CC) --target=riscv32 -march=rv32imac -mabi=ilp32 -c $< -o $@

$(BUILD)/mvpu_rv64_core.elf: $(RV64_CORE_OBJS) $(BUILD)/mvpu_rv64_fast.o src/mvpu_vm.ld
	$(RV_LD) -m elf32lriscv --lto-O1 --gc-sections -T src/mvpu_vm.ld $(RV64_CORE_OBJS) $(BUILD)/mvpu_rv64_fast.o -o $@
	! llvm-objdump -t $@ | grep -q '\.text.*$$d'

$(BUILD)/mvpu_rv64_core.bin: $(BUILD)/mvpu_rv64_core.elf
	$(RV_OBJCOPY) -O binary $< $@

$(BUILD)/mvpu_rv64_bin.h: $(BUILD)/mvpu_rv64_core.bin
	python3 -c 'import sys; b=open(sys.argv[1],"rb").read(); print("static const uint8_t g_mvpu_rv64_bin[] = {" + ",".join(str(x) for x in b) + "};\nstatic const size_t g_mvpu_rv64_bin_len = " + str(len(b)) + ";")' $< > $@

$(BUILD)/mdla5_emit.o: src/mdla5_emit.c include/mdla5.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(JIT_OBJS): $(BUILD)/%.o: src/%.c src/mvpu_jit_internal.h include/mvpu_jit.h include/mvpu_rv64_abi.h | $(BUILD)
	$(CC) $(CFLAGS) -Isrc -c $< -o $@

$(ARCH_OBJS): $(BUILD)/%.o: src/%.c src/mvpu_arch_internal.h include/apusys_open.h include/mvpu25_isa.h include/mvpu_rv64_abi.h include/mvpu_jit.h include/mdla5.h $(BUILD)/mvpu_rv64_bin.h | $(BUILD)
	$(CC) $(CFLAGS) -Isrc -c $< -o $@

$(BUILD)/mvpu_arch: $(BUILD)/apusys_open.o $(ISA_OBJS) $(BUILD)/mdla5_emit.o $(JIT_OBJS) $(ARCH_OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

$(BUILD)/mvpu_arch_host: $(ARCH_SRCS) $(RV64_CORE_SRCS) src/mdla5_emit.c $(JIT_SRCS) src/mvpu_arch_internal.h src/mvpu_rv64_internal.h src/mvpu_jit_internal.h include/mvpu_rv64_abi.h include/mvpu_jit.h include/softfp.h include/mdla5.h | $(BUILD)
	$(HOST_CC) -O2 -Wall -Wextra -Werror -std=c11 -DHOST_SIM -pthread -Iinclude -Isrc $(ARCH_SRCS) $(RV64_CORE_SRCS) src/mdla5_emit.c $(JIT_SRCS) -o $@

$(BUILD)/mvpu_vm_core.o: src/mvpu_vm_core.c include/mvpu_vm_abi.h | $(BUILD)
	$(RV_CC) --target=riscv32 -march=rv32imac -mabi=ilp32 -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-jump-tables -Iinclude -c $< -o $@

$(BUILD)/mvpu_vm_core.elf: $(BUILD)/mvpu_vm_core.o src/mvpu_vm.ld
	$(RV_LD) -m elf32lriscv -T src/mvpu_vm.ld $< -o $@

$(BUILD)/mvpu_vm_core.bin: $(BUILD)/mvpu_vm_core.elf
	$(RV_OBJCOPY) -O binary $< $@

$(BUILD)/mvpu_vm_bin.h: $(BUILD)/mvpu_vm_core.bin
	python3 -c 'import sys; b=open(sys.argv[1],"rb").read(); print("static const uint8_t g_mvpu_vm_bin[] = {" + ",".join(str(x) for x in b) + "};\nstatic const size_t g_mvpu_vm_bin_len = " + str(len(b)) + ";")' $< > $@

$(BUILD)/probe_rv32_kernel.o: src/probe_rv32_kernel.c | $(BUILD)
	$(RV_CC) --target=riscv32 -march=rv32im -mabi=ilp32 -O2 -ffreestanding -fno-builtin -fno-stack-protector -fPIC -c $< -o $@

$(BUILD)/probe_rv32_kernel.elf: $(BUILD)/probe_rv32_kernel.o
	$(RV_LD) -m elf32lriscv --image-base=0x0 -Ttext=0x80 -e rv_test_dram_rw $< -o $@

$(BUILD)/probe_rv32_kernel.bin: $(BUILD)/probe_rv32_kernel.elf
	$(RV_OBJCOPY) -O binary $< $@

$(BUILD)/probe_rv32_bin.h: $(BUILD)/probe_rv32_kernel.bin
	python3 -c 'import sys; b=open(sys.argv[1],"rb").read(); print("static const uint8_t g_probe_rv32_bin[] = {" + ",".join(str(x) for x in b) + "};\nstatic const size_t g_probe_rv32_bin_len = " + str(len(b)) + ";")' $< > $@

$(BUILD)/apusys_open.o: src/apusys_open.c include/apusys_open.h include/mdw_uapi.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mvpu25_isa.o: src/mvpu25_isa.c include/mvpu25_isa.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mvpu25_disasm.o: src/mvpu25_disasm.c include/mvpu25_isa.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mvpu_rv_probe.o: src/mvpu_rv_probe.c include/apusys_open.h include/mvpu25_isa.h $(BUILD)/probe_rv32_bin.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mvpu_rv_probe: $(BUILD)/apusys_open.o $(ISA_OBJS) $(BUILD)/mvpu_rv_probe.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

$(BUILD)/mvpu_linux.o: src/mvpu_linux.c include/apusys_open.h include/mvpu25_isa.h include/mvpu_vm_abi.h $(BUILD)/mvpu_vm_bin.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/mvpu_linux: $(BUILD)/apusys_open.o $(ISA_OBJS) $(BUILD)/mvpu_linux.o
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@

$(BUILD)/mvpu_linux_host: src/mvpu_linux.c src/mvpu_vm_core.c include/mvpu_vm_abi.h
	$(HOST_CC) -O2 -Wall -Wextra -Werror -std=c11 -DHOST_SIM -Iinclude src/mvpu_linux.c src/mvpu_vm_core.c -o $@

test-host: $(BUILD)/mvpu_linux_host $(BUILD)/mvpu25.dtb
	./$(BUILD)/mvpu_linux_host -f guest/Image -b $(BUILD)/mvpu25.dtb -s 2000000 --demo

test-arch-host: $(BUILD)/mvpu_arch_host $(BUILD)/mvpu25_rv64.dtb guest/Image-rv64 guest/arch_riscv64.f2fs
	./$(BUILD)/mvpu_arch_host -f guest/Image-rv64 -b $(BUILD)/mvpu25_rv64.dtb -d guest/arch_riscv64.f2fs -s 2000000 --demo

push-arch: arch guest/Image-rv64 guest/arch_riscv64.f2fs
	bash scripts/push_arch.sh

demo-arch: push-arch
	adb shell "su -c '/data/local/tmp/mvpu_arch/mvpu_arch -f /data/local/tmp/mvpu_arch/Image-rv64 -b /data/local/tmp/mvpu_arch/mvpu25_rv64.dtb -d /data/local/tmp/arch_riscv64.f2fs -s 500000 --demo'"

push: $(BUILD)/mvpu_linux $(BUILD)/mvpu25.dtb guest/Image
	adb shell "mkdir -p /data/local/tmp/mvpu_linux"
	adb push $(BUILD)/mvpu_linux /data/local/tmp/mvpu_linux/mvpu_linux
	adb push $(BUILD)/mvpu25.dtb /data/local/tmp/mvpu_linux/mvpu25.dtb
	adb push guest/Image /data/local/tmp/mvpu_linux/Image
	adb shell "chmod 755 /data/local/tmp/mvpu_linux/mvpu_linux"

demo: push
	adb shell "su -c '/data/local/tmp/mvpu_linux/mvpu_linux -f /data/local/tmp/mvpu_linux/Image -b /data/local/tmp/mvpu_linux/mvpu25.dtb -s 2000000 --demo'"

apk: arch
	cd android && gradle :app:assembleDebug

apk-test:
	cd android && gradle :app:testDebugUnitTest

clean:
	rm -rf $(BUILD)
