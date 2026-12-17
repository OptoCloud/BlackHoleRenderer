// VkCheck.h: what a frame does with the result of an acquire or a present. A lost surface or
// device must stop the frame loop (it used to fall through and record into a dead frame);
// a suboptimal acquire still owns its image and has to be drawn and presented.

#include "Renderer/VkCheck.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

using namespace bhr;

TEST(VkCheck, AcquireProceedsWithAnImageRecreatesWhenOutOfDate)
{
    EXPECT_EQ(ClassifyAcquire(VK_SUCCESS), FrameResultAction::Proceed);
    EXPECT_EQ(ClassifyAcquire(VK_SUBOPTIMAL_KHR), FrameResultAction::Proceed);
    EXPECT_EQ(ClassifyAcquire(VK_ERROR_OUT_OF_DATE_KHR), FrameResultAction::Recreate);
}

TEST(VkCheck, AcquireFailuresAreFatal)
{
    EXPECT_EQ(ClassifyAcquire(VK_ERROR_SURFACE_LOST_KHR), FrameResultAction::Fatal);
    EXPECT_EQ(ClassifyAcquire(VK_ERROR_DEVICE_LOST), FrameResultAction::Fatal);
    EXPECT_EQ(ClassifyAcquire(VK_ERROR_OUT_OF_DEVICE_MEMORY), FrameResultAction::Fatal);
    // An infinite timeout never yields these; if it does, nothing was acquired.
    EXPECT_EQ(ClassifyAcquire(VK_TIMEOUT), FrameResultAction::Fatal);
    EXPECT_EQ(ClassifyAcquire(VK_NOT_READY), FrameResultAction::Fatal);
}

TEST(VkCheck, PresentRecreatesOnSuboptimalAndOutOfDate)
{
    EXPECT_EQ(ClassifyPresent(VK_SUCCESS), FrameResultAction::Proceed);
    EXPECT_EQ(ClassifyPresent(VK_SUBOPTIMAL_KHR), FrameResultAction::Recreate);
    EXPECT_EQ(ClassifyPresent(VK_ERROR_OUT_OF_DATE_KHR), FrameResultAction::Recreate);
    EXPECT_EQ(ClassifyPresent(VK_ERROR_SURFACE_LOST_KHR), FrameResultAction::Fatal);
    EXPECT_EQ(ClassifyPresent(VK_ERROR_DEVICE_LOST), FrameResultAction::Fatal);
}

TEST(VkCheck, FailureMessageNamesTheCallAndTheResult)
{
    try
    {
        VK_CHECK(VK_ERROR_DEVICE_LOST);
        FAIL() << "VK_CHECK did not throw";
    }
    catch (const std::runtime_error& e)
    {
        const std::string msg = e.what();
        EXPECT_NE(msg.find("VK_ERROR_DEVICE_LOST"), std::string::npos) << msg;
        EXPECT_NE(msg.find("TestVkCheck.cpp"), std::string::npos) << msg;
    }
}
