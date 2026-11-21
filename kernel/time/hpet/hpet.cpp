#include <kernel/time/hpet/hpet.h>
#include <kernel/acpi/acpi.h>
#include <kernel/memory/manager.h>

#include <std/format.h>

namespace kernel {

static HPET* s_instance = nullptr;

HPET* HPET::instance() {
    return s_instance;
}

bool HPET::is_initialized() {
    return s_instance != nullptr;
}

void HPET::initialize() {
    if (s_instance) {
        return;
    }

    auto* table = ACPIParser::find<HPETTable>();
    if (!table) {
        return;
    }

    auto* hpet = s_instance = new HPET;
    hpet->init();
}

void HPET::init() {
    auto* hpet = ACPIParser::find<HPETTable>();
    m_registers = reinterpret_cast<HPETRegisters*>(
        MUST(MM->map_physical_region(PhysicalAddress { hpet->address.address }, sizeof(HPETRegisters)))
    );

    this->disable();

    m_registers->main_counter_value = 0;
    GeneralCapabilitiesAndID capabilities(m_registers->general_capabilities_and_id);

    m_counter_clock_period = capabilities.counter_clock_period;
    m_minimum_tick = hpet->minimum_tick;

    u64 frequency = 1'000'000'000'000'000ull / (u64)m_counter_clock_period;
    u32 mhz = frequency / 1'000'000;

    dbgln("HPET:");
    dbgln(" - Timer Count: {}", hpet->comparator_count);
    dbgln(" - Frequency: {} Hz ({} MHz)", frequency, mhz);
    dbgln(" - Minimum tick: {}", m_minimum_tick);
    if (hpet->count_size_cap) {
        dbgln(" - Counter size: 64-bit");
    } else {
        dbgln(" - Counter size: 32-bit");
    }

    m_is_64_bit_counter = hpet->count_size_cap;

    // Replace the PIT and RTC timers
    if (capabilities.legacy_replacement) {
        m_registers->general_configuration = m_registers->general_configuration | (1 << 1);
    }

    m_clock_source = HPETClockSource::create(this);
    m_timers.append(HPETTimer::create(this, 0, 0));

    dbgln();
    this->enable();
}

void HPET::enable() {
    u64 general_configuration = m_registers->general_configuration;
    m_registers->general_configuration = general_configuration | 1;
}

void HPET::disable() {
    u64 general_configuration = m_registers->general_configuration;
    general_configuration &= ~1;

    m_registers->general_configuration = general_configuration;
}

TimerConfiguration* HPET::timer_configuration_for(u8 id) const {
    if (id >= 32) {
        return nullptr;
    }

    return &m_registers->timers[id];
}

HPETClockSource::HPETClockSource(HPET* hpet) : m_hpet(hpet) {
    m_mask = m_hpet->is_64_bit_counter() ? (~0ull) : (~0u);
}

void HPET::wait_ms(u32 ms) {
    if (!ms) {
        return;
    }

    u64 ticks = (ms * 1'000'000'000'000ull + m_counter_clock_period / 2) / m_counter_clock_period;
    u64 mask  = m_is_64_bit_counter ? ~0ull : ~0u;

    u64 start = this->counter();
    while (((this->counter() - start) & mask) < ticks) {
        asm volatile("pause");
    }
}

}
