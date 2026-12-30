TARGET_MACHINE := $(shell $(CC) -dumpmachine)

CHELLOFILES := $(wildcard hello/*.c)
CLWEXT4FILES := $(wildcard lwext4/*.c lwext4/src/*.c)
OLWEXT4FILES := $(CLWEXT4FILES:.c=.o)
CPARTFILES := $(wildcard part/*.c)

ifneq ($(findstring x86_64,$(TARGET_MACHINE)),)
	AS := nasm
	ASFLAGS := -felf64 -static
	CFLAGS := -Wno-multichar -mgeneral-regs-only -mno-red-zone -mcmodel=large -fno-asynchronous-unwind-tables -ffreestanding -masm=intel -I../kernel/src/include -I../kernel/src/arch/x86_64-pc/include

	CPS2FILES := $(wildcard x86_64/ps2/*.c)
	CPCIFILES := $(wildcard x86_64/pci/*.c)
	CNVMEFILES := $(wildcard x86_64/nvme/*.c)
else
	$(error Unsupported architecture: $(TARGET_MACHINE))
endif

.PHONY: all
all: hello.ko lwext4.ko part.ko
ifneq ($(findstring x86_64,$(TARGET_MACHINE)),)
all: ps2.ko pci.ko nvme.ko
endif

hello.ko: $(CHELLOFILES)
	$(CC) -c $(CFLAGS) $< -o $@

lwext4/%.o: lwext4/%.c
	$(CC) -c $(CFLAGS) -Ilwext4/include $< -o $@

lwext4.ko: $(OLWEXT4FILES)
	$(CC) -r -nostdlib $(OLWEXT4FILES) -o $@

part.ko: $(CPARTFILES)
	$(CC) -c $(CFLAGS) $< -o $@

ps2.ko: $(CPS2FILES)
	$(CC) -c $(CFLAGS) $< -o $@

pci.ko: $(CPCIFILES)
	$(CC) -c $(CFLAGS) $< -o $@

nvme.ko: $(CNVMEFILES)
	$(CC) -c $(CFLAGS) $< -o $@

.PHONY: clean
clean:
	rm -rf *.ko $(OLWEXT4FILES)
