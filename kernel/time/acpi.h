#pragma once

#include <kernel/acpi/acpi.h>
#include <kernel/time/clock_source.h>

#include <std/memory.h>
#include <std/optional.h>

namespace kernel {

struct PMTimerInfo {
    acpi::AddressSpace address_space;
    bool is_32_bit;

    u64 address;
};

class ACPIPMClockSource : public ClockSource {
public:
    static constexpr u64 PM_TIMER_FREQUENCY = 3'579'545;

    static RefPtr<ACPIPMClockSource> create(PMTimerInfo timer) {
        return RefPtr(new ACPIPMClockSource(timer));
    }

    static Optional<PMTimerInfo> discover();

    static bool is_available();
    static void wait_ms(u32 ms);

    StringView name() const { return "ACPI PM"; };
    ClockSourceType type() const { return ClockSourceType::ACPI; };

    u64 frequency() const { return PM_TIMER_FREQUENCY; }

    u64 read() const;
    u64 mask() const { return m_mask; }

private:
    ACPIPMClockSource(PMTimerInfo timer);

    u64 m_port = 0;
    u64 m_mask = 0;
};

}
