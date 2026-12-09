#include <kernel/arch/cpu.h>
#include <kernel/arch/processor.h>
#include <cpuid.h>

namespace kernel::arch {

FlatPtr cpu_flags() {
    FlatPtr flags = 0;

#ifdef __x86_64__
    asm volatile(
        "pushfq\n"
        "pop %0\n"
        : "=r"(flags)
    );
#else
    asm volatile(
        "pushf\n"
        "pop %0\n"
        : "=r"(flags)
    );
#endif

    return flags;
}

void wrmsr(u32 msr, u64 value) {
    u32 low = value & 0xFFFFFFFF;
    u32 high = value >> 32;

    asm volatile("wrmsr" :: "a"(low), "d"(high), "c"(msr));
}

u64 rdmsr(u32 msr) {
    u32 low, high;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));

    return (static_cast<u64>(high) << 32) | low;
}

TimerFrequencies query_timer_frequencies() {
    u32 max_basic_leaf = cpuid(0x0).eax;
    if (max_basic_leaf >= 0x15) {
        auto [eax, ebx, ecx, edx] = cpuid(0x15);
        if (ecx != 0 && eax != 0 && ebx != 0) {
            return { (ecx * ebx) / ebx, ecx };
        }
    }

    // Check if hypervisor information is available to us
    if (Processor::current().has_feature(arch::Feature::HYPERVISOR)) {
        u32 max_hypervisor_leaf = cpuid(0x40000000).eax;
        if (max_hypervisor_leaf >= 0x40000010) {
            auto [eax, ebx, ecx, edx] = cpuid(0x40000010);
            if (eax != 0 && ebx != 0) {
                return { eax * 1'000, ebx * 1'000 };
            }
        }
    }

    return {};
}

}
