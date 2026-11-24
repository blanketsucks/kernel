#include <kernel/time/acpi.h>
#include <kernel/arch/io.h>

#include <std/asserts.h>

namespace kernel {

using namespace acpi;

static constexpr size_t x_pm_timer_end = __builtin_offsetof(FADT, x_pm_timer_block) + sizeof(GenericAddressStructure);

static Optional<PMTimerInfo> s_timer_info = {};

Optional<PMTimerInfo> ACPIPMClockSource::discover() {
    auto* fadt = ACPIParser::find<FADT>();
    if (fadt->pm_timer_length != 4) {
        return {};
    } else if (fadt->flags & (1 << 20)) {
        return {};
    }

    bool is_32_bit = fadt->flags & (1 << 8);
    if (fadt->header.length >= x_pm_timer_end) {
        auto& gas = fadt->x_pm_timer_block;

        bool is_valid_address_space =
            (gas.address_space == AddressSpace::SystemMemory || gas.address_space == AddressSpace::SystemIO);

        bool is_valid_address =
            (gas.address != 0 && (gas.address_space != AddressSpace::SystemIO && gas.address <= 0xffff));

        bool is_valid_bit_width = (gas.bit_width == 32 || gas.bit_width == 24) && gas.bit_offset == 0;

        if (is_valid_address_space && is_valid_address && is_valid_bit_width) {
            s_timer_info = PMTimerInfo { gas.address_space, is_32_bit, gas.address };
            return s_timer_info;
        }
    }

    if (fadt->pm_timer_block != 0) {
        s_timer_info = PMTimerInfo { AddressSpace::SystemIO, is_32_bit, fadt->pm_timer_block };
        return s_timer_info;
    }

    return {};
}

bool ACPIPMClockSource::is_available() {
    return s_timer_info.has_value();
}

void ACPIPMClockSource::wait_ms(u32 ms) {
    // Assumes we s_timer_info is populated and address_space == SystemIO.
    // TODO: Find a better way to do this.
    auto& timer = s_timer_info.value();

    u64 ticks = (PM_TIMER_FREQUENCY * ms) / 1'000;
    u64 start = io::read<u32>(timer.address);

    u32 mask = timer.is_32_bit ? 0xffffffff : 0x00ffffff;
    while (((io::read<u32>(timer.address) - start) & mask) < ticks) {
        asm volatile("pause");
    }
}

ACPIPMClockSource::ACPIPMClockSource(PMTimerInfo timer) {
    // TODO: Support SystemMemory
    ASSERT(timer.address_space == AddressSpace::SystemIO);

    m_port = timer.address;
    m_mask = timer.is_32_bit ? 0xffffffff : 0x00ffffff;
}

u64 ACPIPMClockSource::read() const {
    return io::read<u32>(m_port);
}

}
