#include <kernel/arch/cpu.h>
#include <kernel/time/tsc.h>
#include <kernel/time/calibration.h>
#include <kernel/arch/processor.h>

namespace kernel {

TSCClockSource::TSCClockSource() {
    m_frequency = this->calibrate();

    u64 ghz  = m_frequency / 1'000'000'000;
    u64 rest = (m_frequency % 1'000'000'000) / 1'000'000;

    dbgln("TSC frequency calibrated to {}.{} GHz", ghz, rest);
}

u64 TSCClockSource::calibrate() {
    auto [tsc, _] = arch::query_timer_frequencies();
    if (tsc != 0) {
        return tsc;
    } else {
        return calibrate_timer(
            []() { return arch::rdtsc(); },
            [](u64 start) { return arch::rdtsc() - start; }
        );
    }
}

}
