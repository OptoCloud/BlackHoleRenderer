// GUI command queue (App/Ui/UiCommands.h): Exec hands every command to the sink once, in
// push order, then empties the queue; a full queue drops and counts the extra pushes.

#include "App/Ui/UiCommands.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using namespace bhr;

namespace {

// Records what it was given; one overload per command type it cares about, a catch-all for
// the rest (the app's sink has no catch-all, so a new command fails to compile there).
struct FakeSink
{
    std::vector<std::string> log;
    void operator()(const cmd::StartStillJob& c) { log.push_back("still " + c.path + (c.exitWhenDone ? " exit" : "")); }
    void operator()(const cmd::SeekTimeline& c)  { log.push_back("seek " + std::to_string(static_cast<int>(c.t))); }
    void operator()(const cmd::ApplyShell& c)    { log.push_back("shell " + std::to_string(static_cast<int>(c.next.ui))); }
    void operator()(const cmd::Quit&)            { log.push_back("quit"); }
    template <class C>
    void operator()(const C&)                    { log.push_back("other"); }
};

} // namespace

TEST(UiCommands, ExecRunsEveryCommandInPushOrderThenEmpties)
{
    UiCommands q;
    EXPECT_TRUE(q.Push(cmd::SeekTimeline{12.0}));
    EXPECT_TRUE(q.Push(cmd::StartStillJob{"a.exr", true}));
    EXPECT_TRUE(q.Push(cmd::ApplyShell{{shell::UiState::Menu, shell::MenuKind::Pause, 0}}));
    EXPECT_TRUE(q.Push(cmd::StopShip{}));
    EXPECT_TRUE(q.Push(cmd::Quit{}));
    ASSERT_EQ(q.Size(), 5u);

    FakeSink sink;
    Exec(q, sink);
    const std::vector<std::string> want = {"seek 12", "still a.exr exit", "shell 2", "other", "quit"};
    EXPECT_EQ(sink.log, want);
    EXPECT_TRUE(q.Empty());

    // A second Exec on the emptied queue runs nothing.
    Exec(q, sink);
    EXPECT_EQ(sink.log.size(), want.size());
}

TEST(UiCommands, OverloadedLambdasDispatchByType)
{
    UiCommands q;
    (void)q.Push(cmd::SetFlightMode{true});
    (void)q.Push(cmd::ApplyPreset{3});
    int flight = 0, preset = -1, rest = 0;
    Exec(q, Overloaded{
        [&](const cmd::SetFlightMode& c) { flight += c.on ? 1 : 100; },
        [&](const cmd::ApplyPreset& c)   { preset = c.index; },
        [&](const auto&)                 { ++rest; },
    });
    EXPECT_EQ(flight, 1);
    EXPECT_EQ(preset, 3);
    EXPECT_EQ(rest, 0);
}

TEST(UiCommands, FullQueueDropsAndCountsTheExtraPushes)
{
    UiCommands q;
    for (std::size_t i = 0; i < UiCommands::kCapacity; ++i)
        EXPECT_TRUE(q.Push(cmd::SeekTimeline{static_cast<double>(i)}));
    EXPECT_FALSE(q.Push(cmd::Quit{}));
    EXPECT_FALSE(q.Push(cmd::Quit{}));
    EXPECT_EQ(q.Size(), UiCommands::kCapacity);
    EXPECT_EQ(q.Dropped(), 2u);

    FakeSink sink;
    Exec(q, sink);
    ASSERT_EQ(sink.log.size(), UiCommands::kCapacity);   // the dropped Quit never ran
    EXPECT_EQ(sink.log.front(), "seek 0");
    EXPECT_EQ(sink.log.back(), "seek " + std::to_string(UiCommands::kCapacity - 1));

    // The count survives the Exec until it is taken (the app logs it), then starts over.
    EXPECT_EQ(q.TakeDropped(), 2u);
    EXPECT_EQ(q.Dropped(), 0u);
    EXPECT_TRUE(q.Push(cmd::Quit{}));
}

TEST(UiCommands, ClearReleasesWhatTheCommandsHeld)
{
    UiCommands q;
    (void)q.Push(cmd::LoadSceneMesh{std::string(200, 'x')});   // longer than any small-string buffer
    q.Clear();
    EXPECT_TRUE(q.Empty());
    EXPECT_TRUE(std::holds_alternative<std::monostate>(q[0]));
}
