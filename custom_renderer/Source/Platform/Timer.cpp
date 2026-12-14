#include "Timer.h"

namespace bhr {

Timer::Timer()
    : m_start(Clock::now()), m_lastTick(m_start)
{
}

void Timer::Tick()
{
    auto now = Clock::now();
    m_deltaTime = std::chrono::duration<float>(now - m_lastTick).count();
    m_elapsed = std::chrono::duration<float>(now - m_start).count();
    m_lastTick = now;
}

} // namespace bhr
