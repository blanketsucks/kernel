#include <kernel/time/pit.h>
#include <kernel/arch/io.h>
#include <kernel/time/manager.h>

#include <std/format.h>

#define CHANNEL2_GATE 0x61

namespace kernel {

PIT::PIT() : IRQHandler(0) {}

void PIT::start_periodic(u64 hz) {
    u32 divisor = frequency() / hz;

    u8 low = divisor & 0xFF;
    u8 high = (divisor >> 8) & 0xFF;

    io::write<u8>(PIT::Channel0, low);
    io::write<u8>(PIT::Channel0, high);

    this->enable_irq();
    io::write<u8>(Command, Channel0Access | LowHighByte | SquareWave);
}

void PIT::stop() {
    if (!this->is_enabled()) {
        return;
    }

    // TODO: Properly disable channel 0
    this->disable_irq();
}

}
