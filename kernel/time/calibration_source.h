#pragma once

#include <kernel/time/clock_source.h>
#include <std/memory.h>

namespace kernel {

// The entire reason for the existence of this is because we don't want the PIT to be a valid clock source.
class CalibrationSource {
public:
    virtual ~CalibrationSource() = default;

    // Returns the time spent waiting (in nanoseconds).
    virtual u64 busy_wait_ms(u32 ms) = 0;
};

class ClockCalibrationSource : public CalibrationSource {
public:
    static OwnPtr<CalibrationSource> create(ClockSource* clock) {
        return OwnPtr(new ClockCalibrationSource(clock));
    }

    u64 busy_wait_ms(u32 ms) override;

private:
    ClockCalibrationSource(ClockSource* clock) : m_clock(clock) {}

    ClockSource* m_clock = nullptr;
};

class PITCalibrationSource : public CalibrationSource {
public:
    static OwnPtr<CalibrationSource> create() {
        return OwnPtr(new PITCalibrationSource);
    }

    u64 busy_wait_ms(u32 ms) override;
};

}
