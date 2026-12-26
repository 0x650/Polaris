#ifndef PCI_H
#define PCI_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/acpi.h>

struct mcfg_entry {
  uint64_t base;
  uint16_t seg;
  uint8_t start_bus_number;
  uint8_t end_bus_number;
  uint32_t reserved;
} __attribute__((packed));

struct mcfg {
  acpi_header_t header;
  uint64_t reserved;
  struct mcfg_entry entries[];
} __attribute__((packed));

struct pci_device {
  uint32_t id;
  uint16_t vendor_id;
  uint16_t device_id;

  uint8_t classcode;
  uint8_t subclass;
  uint8_t progintf;

  uint8_t bus;
  uint8_t device;

  bool msi_supported;
  bool msix_supported;

  uint16_t msi_offset;
  uint16_t msix_offset;

  bool pcie_supported;
  uint16_t pcie_offset;
};

struct pci_bar {
  uintptr_t base;
  size_t size;
  bool is_mmio;
};

union msi_address {
  struct {
    uint32_t reserved0 : 2;
    uint32_t dest_mode : 1;
    uint32_t redir_hint : 1;
    uint32_t reserved1 : 8;
    uint32_t dest_id : 8;
    uint32_t base_address : 12;
  };

  uint32_t raw;
};

union msi_data {
  struct {
    uint32_t vector : 8;
    uint32_t delivery : 3;
    uint32_t reserved0 : 3;
    uint32_t level : 1;
    uint32_t trigger_mode : 1;
    uint32_t reserved1 : 16;
  };

  uint32_t raw;
};

#define PCI_OFFSET_COMMAND 0x04
#define PCI_OFFSET_STATUS 0x06
#define PCI_OFFSET_PROG_IF 0x09
#define PCI_OFFSET_HEADER_TYPE 0x0E
#define PCI_OFFSET_BASE_CLASS 0x0B
#define PCI_OFFSET_SUB_CLASS 0x0A
#define PCI_OFFSET_SECONDARY_BUS 0x19
#define PCI_OFFSET_BAR0 0x10
#define PCI_OFFSET_BAR1 0x14
#define PCI_OFFSET_BAR2 0x18
#define PCI_OFFSET_BAR3 0x1C
#define PCI_OFFSET_BAR4 0x20
#define PCI_OFFSET_BAR5 0x24
#define PCI_OFFSET_CAP_PTR 0x34
#define PCI_OFFSET_INT_LINE 0x3C
#define PCI_OFFSET_INT_PIN 0x3D

#define PCI_INT_PIN_NONE 0x00
#define PCI_INT_PIN_INTA 0x01
#define PCI_INT_PIN_INTB 0x02
#define PCI_INT_PIN_INTC 0x03
#define PCI_INT_PIN_INTD 0x04

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA 0xCFC

#define PCI_MAX_BUSES 0x100
#define PCI_MAX_DEVICES 0x20
#define PCI_MAX_FUNCTIONS 0x8

#define PCI_TYPE_MULTIFUNC 0x80
#define PCI_TYPE_GENERIC 0x0
#define PCI_TYPE_PCI_BRIDGE 0x1
#define PCI_TYPE_PCI_CARDBUS_BRIDGE 0x2

#define PCI_CLASS_CODE_UNCLASSIFIED 0x0
#define PCI_CLASS_CODE_MASS_STORAGE_CONTROLLER 0x1
#define PCI_CLASS_CODE_NETWORK_CONTROLLER 0x2
#define PCI_CLASS_CODE_DISPLAY_CONTROLLER 0x3
#define PCI_CLASS_CODE_MULTIMEDIA_CONTROLLER 0x4
#define PCI_CLASS_CODE_MEMORY_CONTROLLER 0x5
#define PCI_CLASS_CODE_BRIDGE_DEVICE 0x6
#define PCI_CLASS_CODE_SIMPLE_COMMUNICATION_CONTROLLER 0x7
#define PCI_CLASS_CODE_BASE_SYSTEM_PERIPHERAL 0x8
#define PCI_CLASS_CODE_INPUT_DEVICE_CONTROLLER 0x9
#define PCI_CLASS_CODE_DOCKING_STATION 0xa
#define PCI_CLASS_CODE_PROCESSOR 0xb
#define PCI_CLASS_CODE_SERIAL_BUS_CONTROLLER 0xc
#define PCI_CLASS_CODE_WIRELESS_CONTROLLER 0xd
#define PCI_CLASS_CODE_INTELLIGENT_CONTROLLER 0xe
#define PCI_CLASS_CODE_SATELLITE_COMMUNICATION_CONTROLLER 0xf
#define PCI_CLASS_CODE_ENCRYPTION_CONTROLLER 0x10
#define PCI_CLASS_CODE_SIGNAL_PROCESSING_CONTROLLER 0x11
#define PCI_CLASS_CODE_PROCESSING_ACCELERATOR 0x12
#define PCI_CLASS_CODE_NON_ESSENTIAL_INSTRUMENTATION 0x13
#define PCI_CLASS_CODE_CO_PROCESSOR 0x40
#define PCI_CLASS_CODE_UNASSIGNED_CLASS 0xff

typedef void (*pci_enumerate_callback)(struct pci_device *device, void *ctx);

void pci_init(void);
void pci_write(uint16_t seg, uint8_t bus, uint8_t slot, uint8_t function,
               uint16_t offset, uint32_t value, uint8_t access_size);
uint32_t pci_read(uint16_t seg, uint8_t bus, uint8_t slot, uint8_t function,
                  uint16_t offset, uint8_t access_size);
bool pci_get_bar_n(struct pci_device *device, struct pci_bar *bar, uint8_t n);
bool pci_setup_irq(struct pci_device *dev, size_t index, uint8_t vector,
                   bool edge_triggered, bool deassert);
bool pci_mask(struct pci_device *dev, size_t index, bool mask);
void pci_enumerate_device(uint8_t class, uint8_t subclass, uint16_t vendor_id,
                          uint16_t device_id, pci_enumerate_callback callback,
                          void *ctx, bool by_device_id);

#define PCI_READ_B(DEV, OFF)                                                   \
  (uint8_t)pci_read(0, DEV->bus, DEV->device, 0, OFF, 1)
#define PCI_READ_W(DEV, OFF)                                                   \
  (uint16_t)pci_read(0, DEV->bus, DEV->device, 0, OFF, 2)
#define PCI_READ_D(DEV, OFF)                                                   \
  (uint32_t)pci_read(0, DEV->bus, DEV->device, 0, OFF, 4)

#define PCI_WRITE_B(DEV, OFF, VAL)                                             \
  pci_write(0, DEV->bus, DEV->device, 0, OFF, (uint8_t)VAL, 1)
#define PCI_WRITE_W(DEV, OFF, VAL)                                             \
  pci_write(0, DEV->bus, DEV->device, 0, OFF, (uint16_t)VAL, 2)
#define PCI_WRITE_D(DEV, OFF, VAL)                                             \
  pci_write(0, DEV->bus, DEV->device, 0, OFF, (uint32_t)VAL, 4)

#endif
