TARGET_MACHINE := $(shell $(CC) -dumpmachine)

CHELLOFILES := $(wildcard hello/*.c)

ifneq ($(findstring x86_64,$(TARGET_MACHINE)),)
	AS := nasm
	ASFLAGS := -felf64 -static
	CFLAGS := -c -Wno-multichar -mgeneral-regs-only -mno-red-zone -mcmodel=large -fno-asynchronous-unwind-tables -ffreestanding -masm=intel -I../kernel/src/include -I../kernel/src/arch/x86_64-pc/include

	CPS2FILES := $(wildcard x86_64/ps2/*.c)
	CPCIFILES := $(wildcard x86_64/pci/*.c)
	CNVMEFILES := $(wildcard x86_64/nvme/*.c)
else
    $(error Unsupported architecture: $(TARGET_MACHINE))
endif

.PHONY: all
all:
	$(CC) $(CFLAGS) $(CHELLOFILES) -o hello.ko
ifneq ($(findstring x86_64,$(TARGET_MACHINE)),)
	$(CC) $(CFLAGS) $(CPS2FILES) -o ps2.ko
	$(CC) $(CFLAGS) $(CPCIFILES) -o pci.ko
	$(CC) $(CFLAGS) $(CNVMEFILES) -o nvme.ko
endif

.PHONY: clean
clean:
	rm -rf *.ko
