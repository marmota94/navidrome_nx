#pragma once
#include <chrono>
#include <cstddef>
#include <optional>

enum class RepeatMode { Off, One, Queue };
enum class SleepMode { Off, Minutes, Track, Queue };

struct PlaybackOptions {
    using Clock = std::chrono::steady_clock;
    RepeatMode repeat = RepeatMode::Off;
    SleepMode sleep = SleepMode::Off;
    Clock::time_point deadline{};

    void setSleep(SleepMode mode, unsigned minutes, Clock::time_point now = Clock::now()) {
        sleep = mode;
        deadline = mode == SleepMode::Minutes ? now + std::chrono::minutes(minutes) : Clock::time_point{};
    }
    bool sleepElapsed(Clock::time_point now = Clock::now()) const {
        return sleep == SleepMode::Minutes && now >= deadline;
    }
    long long sleepRemaining(Clock::time_point now = Clock::now()) const {
        if (sleep != SleepMode::Minutes || now >= deadline) return 0;
        return std::chrono::ceil<std::chrono::seconds>(deadline - now).count();
    }
    bool sleepAtTrackEnd(size_t current, size_t count) const {
        return sleep == SleepMode::Track || (sleep == SleepMode::Queue && current + 1 >= count);
    }
    std::optional<size_t> following(size_t current, size_t count) const {
        if (current >= count || sleepAtTrackEnd(current, count)) return {};
        if (repeat == RepeatMode::One && sleep != SleepMode::Queue) return current;
        if (current + 1 < count) return current + 1;
        if (repeat == RepeatMode::Queue) return 0;
        return {};
    }
};
