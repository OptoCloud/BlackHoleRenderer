#pragma once

#include "Utils/ThreadPool.h"

#include <exception>
#include <mutex>

namespace bhr::preview {

// A tile load may throw. Let all pool workers finish before reporting
// the first error on the caller, never unwind through the pool dispatch.
template<class Work>
void PreviewFor(int count, Work work)
{
    std::once_flag failure;
    std::exception_ptr error;
    ParallelFor(static_cast<size_t>(count), [&](size_t i) {
        try { work(static_cast<int>(i)); }
        catch (...) { std::call_once(failure, [&] { error = std::current_exception(); }); }
    });
    if (error) std::rethrow_exception(error);
}

} // namespace bhr::preview
