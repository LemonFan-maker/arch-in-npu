obj-m += mtk_mdla_virt.o
ccflags-y := -I$(src)/../../include

KDIR ?= $(firstword $(wildcard $(CURDIR)/../../build/guest_src/linux-*))

all:
	@test -n "$(KDIR)" || { echo "set KDIR=/path/to/linux-src"; exit 1; }
	$(MAKE) -C $(KDIR) ARCH=riscv LLVM=1 M=$(CURDIR) modules

clean:
	@test -n "$(KDIR)" || exit 0
	$(MAKE) -C $(KDIR) ARCH=riscv LLVM=1 M=$(CURDIR) clean
