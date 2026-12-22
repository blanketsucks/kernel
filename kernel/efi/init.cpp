#include <kernel/efi/uefi.h>
#include <kernel/boot/boot_info.h>

#include <std/utility.h>
#include <std/elf.h>
#include <std/cstring.h>
#include <std/array.h>

#define GET_PAGE(x, index) reinterpret_cast<u64*>(x + (index * PAGE_SIZE))

#define GUID_LOW(guid) *reinterpret_cast<const u64*>(&guid)
#define GUID_HIGH(guid) *reinterpret_cast<const u64*>((u8*)&guid + sizeof(u64))

namespace kernel {

static EFISystemTable* ST = nullptr;

static void println(const char16_t* str) {
    if (!ST) {
        return;
    }

    EFISimpleTextOutputProtocol* stdout = ST->stdout;

    stdout->OutputString(stdout, str);
    stdout->OutputString(stdout, u"\r\n");
}

struct EFIMemoryMap {
    EFIMemoryDescriptor descriptors[512]; // FIXME: Dynamically allocate the descriptors based on the count returned by GetMemoryMap
    size_t count;
    size_t descriptor_size;

    u64 key;
};

struct StaticMemoryMap {
    kernel::MemoryMapEntry entries[512];
    size_t count;
};

struct KernelImage {
    uintptr_t address = 0;
    size_t pages = 0;
};

static EFIMemoryMap s_efi_mmap;
static StaticMemoryMap s_mmap;

static char s_cmdline[4069];

static constexpr char16_t DEFAULT_KERNEL_PATH[] = u"\\kernel";
static constexpr char16_t CMDLINE_PATH[] = u"\\cmdline";

[[gnu::naked]] void _call_kernel_main(const kernel::BootInfo*, u64 hhdm, void* entry) {
    asm volatile(
        "cli\n"
        "cld\n"
        "add %rsi, %rsp\n"
        "call *%rdx\n"
    );
}

static EFIStatus parse_memory_map() {
    u64 count = sizeof(EFIMemoryMap::descriptors);
    u32 descriptor_version = 0;

    EFIStatus status = ST->boot_services->GetMemoryMap(
        &count, s_efi_mmap.descriptors, &s_efi_mmap.key, &s_efi_mmap.descriptor_size, &descriptor_version
    );

    if (EFI_ERROR(status)) {
        println(u"Failed get the memory map");
        return status;
    }

    s_efi_mmap.count = count / s_efi_mmap.descriptor_size;
    return EFI_SUCCESS;
}

static inline EFIMemoryDescriptor* get_memory_descriptor(size_t index) {
    if (index >= s_efi_mmap.count) {
        return nullptr;
    }

    return reinterpret_cast<EFIMemoryDescriptor*>((u8*)s_efi_mmap.descriptors + index * s_efi_mmap.descriptor_size);
}

static bool is_guid_equal(const EFIGUID& a, const EFIGUID& b) {
    return GUID_LOW(a) == GUID_LOW(b) && GUID_HIGH(a) == GUID_HIGH(b);
}

static inline kernel::MemoryType efi_to_kernel_memory_type(u32 efi) {
    switch (efi) {
        case EfiReservedMemoryType:      return kernel::MemoryType::Reserved;
        case EfiLoaderCode:              return kernel::MemoryType::Reserved;
        case EfiLoaderData:              return kernel::MemoryType::Reserved;
        case EfiBootServicesCode:        return kernel::MemoryType::BootloaderReclaimable;
        case EfiBootServicesData:        return kernel::MemoryType::BootloaderReclaimable;
        case EfiRuntimeServicesCode:     return kernel::MemoryType::BootloaderReclaimable;
        case EfiRuntimeServicesData:     return kernel::MemoryType::BootloaderReclaimable;
        case EfiConventionalMemory:      return kernel::MemoryType::Available;
        case EfiUnusableMemory:          return kernel::MemoryType::BadMemory;
        case EfiACPIReclaimMemory:       return kernel::MemoryType::ACPI;
        case EfiACPIMemoryNVS:           return kernel::MemoryType::NVS;
        case EfiMemoryMappedIO:          return kernel::MemoryType::Reserved;
        case EfiMemoryMappedIOPortSpace: return kernel::MemoryType::Reserved;
        case EfiPalCode:                 return kernel::MemoryType::Reserved;
        case EfiPersistentMemory:        return kernel::MemoryType::Reserved;
        case EfiUnacceptedMemoryType:    return kernel::MemoryType::Reserved;

        default: return kernel::MemoryType::Reserved;
    }
}

static void create_kernel_mmap_table(BootInfo& boot_info) {
    parse_memory_map();

    std::memset(&s_mmap, 0, sizeof(StaticMemoryMap));
    for (size_t i = 0; i < s_efi_mmap.count; i++) {

        auto* descriptor = get_memory_descriptor(i);
        if (!descriptor->number_of_pages || !descriptor->physical_start) {
            continue;
        }

        PhysicalAddress base { descriptor->physical_start };
        size_t length = descriptor->number_of_pages * PAGE_SIZE;

        kernel::MemoryType type = efi_to_kernel_memory_type(descriptor->type);
        while (true) {
            auto* descriptor = get_memory_descriptor(i + 1);
            if (!descriptor) {
                break;
            }

            if (efi_to_kernel_memory_type(descriptor->type) == type) {
                length += descriptor->number_of_pages * PAGE_SIZE;
                i++;

                continue;
            }

            break;
        }

        s_mmap.entries[s_mmap.count++] = { base, length, type };
    }

    boot_info.mmap.entries = s_mmap.entries;
    boot_info.mmap.count = s_mmap.count;
}

static EFIStatus get_uefi_framebuffer(EFIHandle image_handle, BootInfo& boot_info) {
    EFIGUID graphics_output_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;

    size_t handle_count = 0;
    EFIHandle* handles = nullptr;

    EFIStatus status = ST->boot_services->LocateHandleBuffer(
        ByProtocol,
        &graphics_output_guid,
        nullptr,
        &handle_count,
        &handles
    );

    if (EFI_ERROR(status) || handle_count == 0) {
        return EFIERR(0);
    }

    EFIGraphicsOutputProtocol* gop = nullptr;
    status = ST->boot_services->OpenProtocol(
        handles[0],
        &graphics_output_guid,
        reinterpret_cast<void**>(&gop),
        image_handle,
        nullptr,
        EFI_OPEN_PROTOCOL_GET_PROTOCOL
    );

    ST->boot_services->FreePool(handles);
    if (EFI_ERROR(status)) {
        return status;
    }

    if (gop->mode->info->pixel_format != PixelBlueGreenRedReserved8BitPerColor) {
        return EFIERR(0);
    }

    boot_info.framebuffer.address = gop->mode->framebuffer_base;
    boot_info.framebuffer.pitch = gop->mode->info->pixels_per_scanline;
    boot_info.framebuffer.width = gop->mode->info->horizontal_resolution;
    boot_info.framebuffer.height = gop->mode->info->vertical_resolution;
    boot_info.framebuffer.bpp = 32;

    return EFI_SUCCESS;
}

static EFIStatus read_cmdline_file(EFIFileProtocol* root) {
    EFIFileProtocol* file = nullptr;
    EFIStatus status = root->Open(root, &file, CMDLINE_PATH, EFI_FILE_MODE_READ, 0);

    if (EFI_ERROR(status)) {
        return status;
    }

    size_t size = sizeof(s_cmdline);
    status = file->Read(file, &size, reinterpret_cast<void*>(s_cmdline));

    if (EFI_ERROR(status)) {
        return status;
    }

    file->Close(file);
    return EFI_SUCCESS;
}

static KernelImage read_kernel_image(EFIFileProtocol* root) {
    EFIFileProtocol* file = nullptr;
    EFIStatus status = root->Open(root, &file, DEFAULT_KERNEL_PATH, EFI_FILE_MODE_READ, 0);

    if (EFI_ERROR(status)) {
        println(u"Failed to open kernel file");
        return {};
    }

    u8 buffer[sizeof(EFIFileInfo) + sizeof(DEFAULT_KERNEL_PATH)];
    EFIGUID information_type = EFI_FILE_INFO_ID;

    u64 buffer_size = sizeof(buffer);
    status = file->GetInfo(file, &information_type, &buffer_size, &buffer);

    if (EFI_ERROR(status)) {
        println(u"Failed to get kernel file information");
        return {};
    }

    EFIFileInfo* file_info = reinterpret_cast<EFIFileInfo*>(buffer);

    size_t unaligned_size = file_info->file_size;
    size_t size = std::align_up(unaligned_size, PAGE_SIZE);

    size_t pages = size / PAGE_SIZE;

    uintptr_t address = 0;
    status = ST->boot_services->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &address);

    if (EFI_ERROR(status)) {
        println(u"Failed to allocate memory for kernel file");
        return {};
    }

    status = file->Read(file, &unaligned_size, reinterpret_cast<void*>(address));
    if (EFI_ERROR(status)) {
        println(u"Failed to read kernel file");
        ST->boot_services->FreePages(address, pages);

        return {};
    }

    return { address, pages };
}

static u64* get_page_table(u8* tables, size_t n) {
    return reinterpret_cast<u64*>(tables + (n * PAGE_SIZE));
}

static void prepare_kernel_page_tables(
    u8* tables,
    VirtualAddress hhdm,
    VirtualAddress kernel_virtual_base
) {
    // TODO: I don't like these hardcoded indices.
    u64* pml4t = get_page_table(tables, 0);

    u64* pdpt = get_page_table(tables, 1);
    u64* pd[4] = {
        get_page_table(tables, 2), get_page_table(tables, 3),
        get_page_table(tables, 3), get_page_table(tables, 5)
    };

    u64* kernel_pdpt = get_page_table(tables, 6);
    u64* kernel_pd[2] = { get_page_table(tables, 7), get_page_table(tables, 8) };

    pml4t[0] = reinterpret_cast<u64>(pdpt) | 0x3;
    for (size_t i = 0; i < 4; i++) {
        pdpt[i] = reinterpret_cast<u64>(pd[i]) | 0x3;
    }

    for (size_t i = 0; i < 4; i++) {
        for (size_t j = 0; j < 512; j++) {
            pd[i][j] = (i * GiB + j * (2 * MiB)) | 0x83;
        }
    }

    u32 pml4e = (hhdm >> 39) & 0x1ff;
    pml4t[pml4e] = reinterpret_cast<u64>(pdpt) | 0x3;

    pml4e = ((kernel_virtual_base >> 39) & 0x1ff);
    pml4t[pml4e] = reinterpret_cast<u64>(kernel_pdpt) | 0x3;

    for (size_t i = 0; i < 2; i++) {
        u32 pdpte = ((kernel_virtual_base + i * GiB) >> 30) & 0x1ff;
        kernel_pdpt[pdpte] = reinterpret_cast<u64>(kernel_pd[i]) | 0x3;
    }
}

static void map_kernel_image(
    u8* kernel_image,
    std::Array<Elf64_Phdr, 16> kernel_program_headers,
    PhysicalAddress kernel_physical_base,
    VirtualAddress kernel_virtual_base,
    VirtualAddress kernel_virtual_end,
    u64** kernel_pd
) {
    for (VirtualAddress address = kernel_virtual_base; address < kernel_virtual_end; address = address.offset(2 * MiB)) {
        PhysicalAddress pa = kernel_physical_base.offset(address - kernel_virtual_base);

        u32 pdpt = (address >> 30) & 0x1ff;
        u32 pdt = (address >> 21) & 0x1ff;

        kernel_pd[pdpt - 0x1fe][pdt] = pa.value() | 0x83;
    }

    PhysicalAddress kernel_image_address { kernel_image };
    for (auto& ph : kernel_program_headers) {
        if (ph.p_type != PT_LOAD) {
            continue;
        }

        PhysicalAddress dst = kernel_physical_base.offset(ph.p_vaddr - kernel_virtual_base);
        PhysicalAddress src = kernel_image_address.offset(ph.p_offset);

        size_t size = ph.p_filesz;

        std::memcpy(dst.to_ptr(), src.to_ptr(), size);
        std::memset(reinterpret_cast<void*>(dst + size), 0, ph.p_memsz - size);
    }
}

static PhysicalAddress find_kernel_physical_base(size_t kernel_pages) {
    PhysicalAddress kernel_physical_base;

    // We can't use AllocatePages directly to allocate memory directly since
    // that only gives us 4Kb aligned pages while we need 2Mb aligned pages.
    for (size_t i = 0; i < s_efi_mmap.count; i++) {
        auto* descriptor = get_memory_descriptor(i);
        if (descriptor->type != EfiConventionalMemory && descriptor->type != EfiLoaderData) {
            continue;
        }

        if (descriptor->number_of_pages < kernel_pages) {
            continue;
        }

        if (descriptor->physical_start % (2 * MiB)) {
            size_t aligned = std::align_up(descriptor->physical_start, 2 * MiB);
            size_t offset = aligned - descriptor->physical_start;

            if (descriptor->number_of_pages < (kernel_pages + offset / PAGE_SIZE)) {
                continue;
            }

            kernel_physical_base = PhysicalAddress { aligned };
            EFIStatus status = ST->boot_services->AllocatePages(
                AllocateAddress,
                EfiLoaderData,
                kernel_pages,
                reinterpret_cast<FlatPtr*>(&kernel_physical_base)
            );

            if (EFI_ERROR(status)) {
                continue;
            }

            break;
        }

        kernel_physical_base = PhysicalAddress { descriptor->physical_start };
        EFIStatus status = ST->boot_services->AllocatePages(
            AllocateAddress,
            EfiLoaderData,
            kernel_pages,
            reinterpret_cast<FlatPtr*>(&kernel_physical_base)
        );

        if (EFI_ERROR(status)) {
            continue;
        }

        break;
    }

    return kernel_physical_base;
}

static void find_relevant_configuration_tables(BootInfo& boot_info) {
    for (size_t i = 0; i < ST->number_of_table_entries; i++) {
        auto& config = ST->configuration_table[i];
        if (is_guid_equal(config.vendor_guid, EFI_ACPI_TABLE_GUID)) {
            boot_info.rsdp = config.vendor_table;
            break;
        }
    }
}

extern "C" EFIStatus efi_main(EFIHandle image_handle, EFISystemTable* sys_table) {
    ST = sys_table;

    EFIGUID loaded_image_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    EFILoadedImageProtocol* lip = nullptr;

    EFIStatus status = sys_table->boot_services->OpenProtocol(
        image_handle,
        &loaded_image_guid,
        reinterpret_cast<void**>(&lip),
        image_handle,
        nullptr,
        EFI_OPEN_PROTOCOL_GET_PROTOCOL
    );

    if (EFI_ERROR(status)) {
        println(u"Failed to open Loaded Image Protocol");
        return status;
    }

    EFIGUID simple_file_system_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    EFISimpleFileSystemProtocol* sfs = nullptr;

    status = sys_table->boot_services->OpenProtocol(
        lip->device_handle,
        &simple_file_system_guid,
        reinterpret_cast<void**>(&sfs),
        lip->device_handle,
        nullptr,
        EFI_OPEN_PROTOCOL_GET_PROTOCOL
    );

    if (EFI_ERROR(status)) {
        println(u"Failed to open Simple File System Protocol");
        return status;
    }

    EFIFileProtocol* root = nullptr;
    status = sfs->OpenVolume(sfs, &root);

    if (EFI_ERROR(status)) {
        println(u"Failed to open root volume");
        return status;
    }

    read_cmdline_file(root);
    auto [address, pages] = read_kernel_image(root);

    u8* kernel_image = reinterpret_cast<u8*>(address);

    Elf64_Ehdr* header = reinterpret_cast<Elf64_Ehdr*>(kernel_image);
    std::Array<Elf64_Phdr, 16> kernel_program_headers;

    std::memset(kernel_program_headers.data(), 0, kernel_program_headers.size() * sizeof(Elf64_Phdr));
    if (header->e_phnum > 16) {
        println(u"Kernel has too many program headers");
        sys_table->boot_services->FreePages(address, pages);

        return EFI_LOAD_ERROR;
    }

    std::memcpy(kernel_program_headers.data(), kernel_image + header->e_phoff, header->e_phnum * sizeof(Elf64_Phdr));

    u8* tables = nullptr;
    // Allocate 9 pages for the kernel.
    //   1 page for the PML4T.
    //   1 page for the identity-mapped PDPT and the accompanying 4 PDs (Identity mapping the first 4GB of memory).
    //   1 page for the kernel PDPT and the accompanying 2 PDs (The kernel occupies the upper 2GB of virtual memory).
    status = sys_table->boot_services->AllocatePages(
        AllocateAnyPages, EfiLoaderData, 1 + 1 + 4 + 1 + 2, reinterpret_cast<uintptr_t*>(&tables)
    );

    if (EFI_ERROR(status)) {
        println(u"Failed to allocate memory for kernel page tables");
        sys_table->boot_services->FreePages(address, pages);

        return status;
    }

    std::memset(tables, 0, PAGE_SIZE * 9);

    VirtualAddress kernel_virtual_base { 0xffffffff80000000 };
    VirtualAddress kernel_virtual_end = kernel_virtual_base;
    VirtualAddress hhdm { 0xffff800000000000 };

    for (size_t i = 0; i < header->e_phnum; i++) {
        auto& ph = kernel_program_headers[i];
        if (ph.p_type != PT_LOAD) {
            continue;
        }

        VirtualAddress end { ph.p_vaddr + ph.p_memsz };
        if (end > kernel_virtual_end) {
            kernel_virtual_end = end;
        }
    }

    kernel_virtual_end = kernel_virtual_end.align_up(2 * MiB);

    size_t kernel_size = kernel_virtual_end - kernel_virtual_base;
    size_t kernel_pages = kernel_size / PAGE_SIZE;

    prepare_kernel_page_tables(tables, hhdm, kernel_virtual_base);

    status = parse_memory_map();
    if (EFI_ERROR(status)) {
        println(u"Failed to parse UEFI memory map");

        sys_table->boot_services->FreePages(reinterpret_cast<FlatPtr>(tables), 9);
        sys_table->boot_services->FreePages(address, pages);

        return status;
    }

    PhysicalAddress kernel_physical_base = find_kernel_physical_base(kernel_pages);
    if (!kernel_physical_base) {
        println(u"Failed to find a suitable physical address for the kernel");

        sys_table->boot_services->FreePages(reinterpret_cast<FlatPtr>(tables), 9);
        sys_table->boot_services->FreePages(address, pages);

        return EFI_LOAD_ERROR;
    }

    u64* pml4t = get_page_table(tables, 0);
    u64* kernel_pd[2] = { get_page_table(tables, 7), get_page_table(tables, 8) };

    map_kernel_image(
        kernel_image, kernel_program_headers,
        kernel_physical_base, kernel_virtual_base, kernel_virtual_end,
        kernel_pd
    );

    asm volatile("mov %0, %%cr3" :: "r"(pml4t));

    BootInfo boot_info;
    std::memset(&boot_info, 0, sizeof(BootInfo));

    boot_info.kernel_virtual_base = kernel_virtual_base;
    boot_info.kernel_physical_base = kernel_physical_base;
    boot_info.kernel_size = kernel_size;
    boot_info.kernel_heap_base = kernel_virtual_base + 1 * GiB;
    boot_info.hhdm = hhdm;
    boot_info.cmdline = s_cmdline + hhdm;
    boot_info.pml4t = pml4t;

    create_kernel_mmap_table(boot_info);
    find_relevant_configuration_tables(boot_info);
    get_uefi_framebuffer(image_handle, boot_info);

    status = sys_table->boot_services->ExitBootServices(image_handle, s_efi_mmap.key);
    if (EFI_ERROR(status)) {
        println(u"Failed to exit boot services");
        return status;
    }

    _call_kernel_main(
        reinterpret_cast<BootInfo*>((u8*)&boot_info + hhdm),
        hhdm,
        reinterpret_cast<void*>(header->e_entry)
    );

    return EFI_SUCCESS;
}

}
