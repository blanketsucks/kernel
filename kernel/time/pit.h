#pragma once

#include <kernel/arch/irq.h>
#include <kernel/time/event_timer.h>

#include <std/memory.h>

namespace kernel {

class PIT : public EventTimer, IRQHandler {
public:
    enum Access {
        Countdown     = 0x0,
        OneShot       = 0x1,
        RateGenerator = 0x2,
        SquareWave    = 0x3,

        Channel0Access = 0x00,
        Channel1Access = 0x40,
        Channel2Access = 0x80,

        LatchCount  = 0x00,
        LowByte     = 0x10,
        HighByte    = 0x20,
        LowHighByte = 0x30,
    };

    enum Port : u16 {
        Channel0 = 0x40,
        Channel1 = 0x41,
        Channel2 = 0x42,
        Command  = 0x43,

        Channel2Gate = 0x61
    };

    static constexpr u32 INPUT_CLOCK = 1'193'182;

    static RefPtr<PIT> create() {
        return RefPtr(new PIT);
    }

    StringView name() const override { return "PIT"; }
    EventTimerType type() const override { return EventTimerType::PIT; }
    u64 frequency() const override { return INPUT_CLOCK; };

    bool supports_oneshot() const override { return false; }
    bool supports_periodic() const override { return true; }

    void start_periodic(u64 hz) override;
    void start_oneshot(u64) override {};

    void stop() override;

    void handle_irq() override { dispatch(); }

private:
    PIT();
};

}
