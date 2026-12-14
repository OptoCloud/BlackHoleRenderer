#pragma once

#include <chrono>

namespace bhr {

class Timer
{
public:
    Timer();

    void  Tick();
    float DeltaTime() const { return m_deltaTime; }
    float ElapsedTime() const { return m_elapsed; }

private:
    using Clock = std::chrono::high_resolution_clock;
    using TimePoint = Clock::time_point;

    TimePoint m_start;
    TimePoint m_lastTick;
    float     m_deltaTime = 0.f;
    float     m_elapsed   = 0.f;
};

} // namespace bhr
