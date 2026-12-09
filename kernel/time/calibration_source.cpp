#include <kernel/time/calibration_source.h>
#include <kernel/time/pit.h>
#include <kernel/arch/cpu.h>
#include <kernel/arch/io.h>

#include <std/asserts.h>

namespace kernel {

u64 ClockCalibrationSource::busy_wait_ms(u32 ms) {
    ASSERT(ms <= 1'000);

    u64 ticks = (m_clock->frequency() * ms + 500) / 1000;

    u64 start = m_clock->read();
    u64 elapsed = 0;

    do {
        arch::pause();
        elapsed = (m_clock->read() - start) & m_clock->mask();
    } while (elapsed < ticks);

    return static_cast<u64>((static_cast<u128>(elapsed) * 1'000'000'000ull) / m_clock->frequency());
}

u64 PITCalibrationSource::busy_wait_ms(u32 ms) {
    static constexpr u32 MAX_CHUNK_MS = 20;

    u64 ticks = 0;
    while (ms > 0) {
        u32 chunk  = (ms > MAX_CHUNK_MS) ? MAX_CHUNK_MS : ms;
        u16 reload = static_cast<u16>((PIT::INPUT_CLOCK * chunk + 500) / 1000);

        u8 gate = io::read<u8>(PIT::Channel2Gate) & ~0b11; // Disable gate and speaker
        io::write<u8>(PIT::Channel2Gate, gate);

        io::write<u8>(PIT::Command, PIT::Channel2Access | PIT::LowHighByte);
        io::write<u8>(PIT::Channel2, reload & 0xFF);
        io::write<u8>(PIT::Channel2, (reload >> 8));

        io::write<u8>(PIT::Channel2Gate, gate | 1); // Enable countdown

        while ((io::read<u8>(PIT::Channel2Gate) & 0x20) == 0) {
            arch::pause();
        }

        ticks += reload;
        ms    -= chunk;
    }

    return static_cast<u64>((static_cast<u128>(ticks) * 1'000'000'000ull) / PIT::INPUT_CLOCK);
}

}
