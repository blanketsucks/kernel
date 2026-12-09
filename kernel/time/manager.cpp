#include <kernel/time/manager.h>
#include <kernel/time/hpet/timer.h>
#include <kernel/time/hpet/hpet.h>
#include <kernel/time/rtc.h>
#include <kernel/time/pit.h>
#include <kernel/time/tsc.h>
#include <kernel/time/acpi.h>
#include <kernel/acpi/acpi.h>
#include <kernel/process/scheduler.h>
#include <kernel/arch/interrupts/apic.h>
#include <kernel/process/wait_queue.h>

#include <std/asserts.h>

namespace kernel {

static String format_hertz(u64 hz) {
    if (hz < 1'000) {
        return std::format("{} Hz", hz);
    } else if (hz < 1'000'000) {
        u64 khz  = hz / 1'000;
        u64 rest = hz % 1'000;

        return std::format("{}.{} KHz", khz, rest);
    } else if (hz < 1'000'000'000) {
        u64 mhz  = hz / 1'000'000;
        u64 rest = (hz % 1'000'000) / 1'000;

        return std::format("{}.{} MHz", mhz, rest);
    } else {
        u64 ghz = hz / 1'000'000'000;
        u64 rest = (hz % 1'000'000'000) / 1'000'000;

        return std::format("{}.{} GHz", ghz, rest);
    }
}

static TimeManager* s_instance = nullptr;

void TimeManager::initialize() {
    if (!s_instance) {
        s_instance = new TimeManager();
    }

    s_instance->init();
}

TimeManager* TimeManager::instance() {
    return s_instance;
}

CalibrationSource* TimeManager::calibration_source() {
    return s_instance->m_calibration_source.ptr();
}

void TimeManager::init() {
    rtc::init();
    m_epoch_time = Duration::from_seconds(rtc::boot_time());

    HPET::initialize();
    this->discover();

    m_clock_source = this->pick_best_clock_source();
    m_event_timer  = this->pick_best_event_timer();

    dbgln("Available clock sources:");
    for (auto& clock_source : m_clock_sources) {
        dbgln(" - {}", clock_source->name());
    }

    dbgln("Available event timers:");
    for (auto& event_timer : m_event_timers) {
        dbgln(" - {}", event_timer->name());
    }

    dbgln("Time Manager:");
    dbgln(" - Event timer: {} @ {}", m_event_timer->name(), format_hertz(m_event_timer->frequency()));
    dbgln(" - Clock source: {} @ {}", m_clock_source->name(), format_hertz(m_clock_source->frequency()));
    dbgln();

    m_event_timer->set_callback([this]() {
        this->timer_tick();
    });

    m_event_timer->start_periodic(DEFAULT_FREQUENCY);
}

void TimeManager::discover() {
    this->discover_basic_timers();

    // Once we have discovered the clock sources whose frequencies are already known, we can initialize
    // the ones that need calibration.
    if (m_clock_sources.empty()) {
        m_calibration_source = PITCalibrationSource::create();
    } else {
        auto* clock_source = this->pick_best_clock_source();
        m_calibration_source = ClockCalibrationSource::create(clock_source);
    }

    // We only care about the TSC if its frequency is invariant through CPU states.
    if (Processor::current().has_feature(arch::Feature::INVARIANT_TSC)) {
        m_clock_sources.append(TSCClockSource::create());
    }

    if (APIC::is_initialized()) {
        auto& apic = APIC::instance();
        auto timer = apic.create_timer();

        m_event_timers.append(move(timer));
    }

    ASSERT_MSG(!m_clock_sources.empty(), "No clock source found on this system.");
}

void TimeManager::discover_basic_timers() {
    auto timer = ACPIPMClockSource::discover();
    if (timer.has_value()) {
        m_clock_sources.append(ACPIPMClockSource::create(timer.release_value()));
    }

    if (HPET::is_initialized()) {
        auto* hpet = HPET::instance();

        m_clock_sources.append(hpet->clock_source());
        m_event_timers.append(hpet->timer(0));
    }

    m_event_timers.append(PIT::create());
}

ClockSource* TimeManager::pick_best_clock_source() {
    RefPtr<ClockSource> best = m_clock_sources[0];
    if (m_clock_sources.size() == 1) {
        return best.ptr();
    }

    for (auto& clock_source : m_clock_sources) {
        if (clock_source->type() > best->type()) {
            best = clock_source;
        }
    }

    return best.ptr();
}

EventTimer* TimeManager::pick_best_event_timer() {
    RefPtr<EventTimer> best = m_event_timers[0];
    for (auto& event_timer : m_event_timers) {
        if (event_timer->type() > best->type()) {
            best = event_timer;
        }
    }

    return best.ptr();
}

void TimeManager::add_waiter(WaitEntry& entry) {
    auto* tm = s_instance;
    ASSERT(tm);

    tm->m_waiters.with([&](ClockList& clocks) {
        auto& list = clocks[entry.m_deadline.clock_id()];
        for (auto& other : list) {
            if (other.m_deadline.at() > entry.m_deadline.at()) {
                list.insert_before(other, entry);
                return;
            }
        }

        list.append(entry);
    });
}

void TimeManager::cancel_waiter(WaitEntry& entry) {
    auto* tm = s_instance;
    ASSERT(tm);

    tm->m_waiters.with([&](ClockList& clocks) {
        auto& list = clocks[entry.m_deadline.clock_id()];
        list.remove(entry);
    });
}

Duration TimeManager::query_time(clockid_t clock_id) {
    if (clock_id == CLOCK_REALTIME) {
        return s_instance->epoch_time();
    } else if (clock_id == CLOCK_MONOTONIC) {
        return s_instance->monotonic_time();
    }

    return Duration::from_nanoseconds(0);
}

time_t TimeManager::boot_time() {
    return rtc::boot_time();
}

void TimeManager::timer_tick() {
    auto& processor = Processor::current();
    if (processor.cpu() == 0) {
        this->update_time();
    }

    this->wakeup_waiters();
    processor.invoke_scheduler_async();
}

void TimeManager::update_time() {
    u64 now = m_clock_source->read();
    u64 cycles = (now - m_last_counter) & m_clock_source->mask();

    auto [ns, frac] = cycles_to_ns(cycles, m_ns_frac);
    u64 total_ns = static_cast<u64>(m_ns) + ns;

    u32 iteration = m_timer_update2.fetch_add(1, std::MemoryOrder::Acquire);

    {
        m_last_counter = now;
        m_ns_frac      = frac;

        m_seconds_since_boot += total_ns / 1'000'000'000ull;
        m_ns = static_cast<u32>(total_ns % 1'000'000'000ull);

        m_epoch_time += Duration::from_nanoseconds(ns);
    }

    m_timer_update1.store(iteration + 1, std::MemoryOrder::Release);
}

void TimeManager::wakeup_waiters() {
    m_waiters.with([](ClockList& clocks) {
        for (auto& list : clocks) {
            while (!list.empty()) {
                auto& entry = list.first();
                if (!entry.m_deadline.is_expired()) {
                    break;
                }

                entry.m_queue->on_timeout(entry);
                list.remove(entry);
            }
        }
    });
}

Duration TimeManager::epoch_time() {
    Duration time;
    u32 iteration;

    // We do this in order to avoid reading the time while it is being updated.
    // So we wait until the update is done before returning the time. The same applies to monotonic_time().
    // Took from SerenityOS. https://github.com/SerenityOS/serenity/blob/80f586503daf0ecd0eac858e8b8e7e53b43065ae/Kernel/Time/TimeManagement.cpp#L178
    do {
        iteration = m_timer_update1.load(std::MemoryOrder::Acquire);
        time = m_epoch_time;
    } while (iteration != m_timer_update2.load(std::MemoryOrder::Acquire));

    return time;
}

Duration TimeManager::monotonic_time() {
    u64 seconds, last_counter, frac;
    u32 iteration, ns;

    do {
        iteration = m_timer_update1.load(std::MemoryOrder::Acquire);

        seconds = m_seconds_since_boot;
        ns = m_ns;
        last_counter = m_last_counter;
        frac = m_ns_frac;
    } while (iteration != m_timer_update2.load(std::MemoryOrder::Acquire));

    u64 cycles = (m_clock_source->read() - last_counter) & m_clock_source->mask();
    u64 total_ns = static_cast<u64>(ns) + cycles_to_ns(cycles, frac).ns;

    return Duration(
        seconds + total_ns / 1'000'000'000ull,
        static_cast<u32>(total_ns % 1'000'000'000ull)
    );
}

auto TimeManager::cycles_to_ns(u64 cycles, u64 frac) -> NSConv {
    u64 frequency = m_clock_source->frequency();

    u64 secs = cycles / frequency;
    u64 rem  = cycles % frequency;

    u64 acc = rem  * 1'000'000'000 + frac;
    u64 ns  = secs * 1'000'000'000 + (acc / frequency);

    return { ns, acc % frequency };
}

}
