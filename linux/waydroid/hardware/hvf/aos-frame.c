// SPDX-License-Identifier: GPL-2.0-or-later
// 每台測試虛擬機獨享一個匿名映射。只包含視窗像素，沒有主機指標、磁碟或 DMA。
#include "qemu/osdep.h"
#include "qapi/error.h"
#include "qemu/module.h"
#include "hw/pci/pci_device.h"
#include "hw/core/qdev-properties.h"

#define TYPE_AOS_FRAME "aos-frame"
#define AOS_FRAME_BYTES (8u << 20)
OBJECT_DECLARE_SIMPLE_TYPE(AOSFrame, AOS_FRAME)

struct AOSFrame {
    PCIDevice parent_obj;
    MemoryRegion bar;
    int32_t fd;
    void *pixels;
};

static void frame_realize(PCIDevice *pci, Error **errp)
{
    AOSFrame *s = AOS_FRAME(pci);
    struct stat st;
    if (s->fd < 3 || fstat(s->fd, &st) || st.st_size != AOS_FRAME_BYTES ||
        (st.st_mode & S_IFMT) || st.st_nlink || st.st_uid != geteuid()) {
        error_setg(errp, "無效的虛擬顯示緩衝區");
        return;
    }
    s->pixels = mmap(NULL, AOS_FRAME_BYTES, PROT_READ | PROT_WRITE,
                     MAP_SHARED, s->fd, 0);
    if (s->pixels == MAP_FAILED) {
        error_setg_errno(errp, errno, "無法建立虛擬顯示映射");
        return;
    }
    close(s->fd);
    s->fd = -1;
    memory_region_init_ram_ptr(&s->bar, OBJECT(s), TYPE_AOS_FRAME,
                               AOS_FRAME_BYTES, s->pixels);
    pci_register_bar(pci, 0, PCI_BASE_ADDRESS_SPACE_MEMORY |
                     PCI_BASE_ADDRESS_MEM_PREFETCH, &s->bar);
}

static void frame_exit(PCIDevice *pci)
{
    AOSFrame *s = AOS_FRAME(pci);
    munmap(s->pixels, AOS_FRAME_BYTES);
}

static const Property frame_props[] = {
    DEFINE_PROP_INT32("fd", AOSFrame, fd, -1),
};

static void frame_class_init(ObjectClass *klass, const void *data)
{
    PCIDeviceClass *pci = PCI_DEVICE_CLASS(klass);
    DeviceClass *dc = DEVICE_CLASS(klass);
    pci->realize = frame_realize;
    pci->exit = frame_exit;
    pci->vendor_id = PCI_VENDOR_ID_QEMU;
    pci->device_id = 0xa051;
    pci->class_id = PCI_CLASS_OTHERS;
    dc->hotpluggable = false;
    device_class_set_props(dc, frame_props);
}

static const TypeInfo frame_types[] = {
    {
        .name = TYPE_AOS_FRAME,
        .parent = TYPE_PCI_DEVICE,
        .instance_size = sizeof(AOSFrame),
        .class_init = frame_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { INTERFACE_CONVENTIONAL_PCI_DEVICE }, { }
        },
    }
};

DEFINE_TYPES(frame_types)
