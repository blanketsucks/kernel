#include <kernel/time/acpi.h>
#include <kernel/arch/io.h>

#include <std/asserts.h>

namespace kernel {

using namespace acpi;

static constexpr size_t x_pm_timer_end = __builtin_offsetof(FADT, x_pm_timer_block) + sizeof(GenericAddressStructure);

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
            return PMTimerInfo { gas.address_space, is_32_bit, gas.address };
        }
    }

    if (fadt->pm_timer_block != 0) {
        return PMTimerInfo { AddressSpace::SystemIO, is_32_bit, fadt->pm_timer_block };
    }

    return {};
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
