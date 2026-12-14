// BHR_* environment switches (Utils/Env.h).

#include <gtest/gtest.h>

#include "Utils/Env.h"

#include <cstdlib>

namespace {

void SetEnv(const char* name, const char* value)
{
#if defined(_WIN32)
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

} // namespace

TEST(Env, NumberParsesClampsAndRejectsJunk)
{
    double d = 7.0;
    SetEnv("BHR_TEST_NUM", "2.5");
    EXPECT_TRUE(bhr::EnvNumber("BHR_TEST_NUM", d));
    EXPECT_DOUBLE_EQ(d, 2.5);

    SetEnv("BHR_TEST_NUM", "99");
    EXPECT_TRUE(bhr::EnvNumber("BHR_TEST_NUM", d, 0.0, 10.0));
    EXPECT_DOUBLE_EQ(d, 10.0);

    d = 7.0;
    SetEnv("BHR_TEST_NUM", "12abc");          // atof would have read 12
    EXPECT_FALSE(bhr::EnvNumber("BHR_TEST_NUM", d));
    EXPECT_DOUBLE_EQ(d, 7.0);
    SetEnv("BHR_TEST_NUM", "x");              // atof would have read 0
    EXPECT_FALSE(bhr::EnvNumber("BHR_TEST_NUM", d));
    EXPECT_DOUBLE_EQ(d, 7.0);

    int i = 3;
    SetEnv("BHR_TEST_NUM", "16");
    EXPECT_TRUE(bhr::EnvNumber("BHR_TEST_NUM", i, 1, 8));
    EXPECT_EQ(i, 8);
    float f = 0.0f;
    SetEnv("BHR_TEST_NUM", "-1.5 ");
    EXPECT_TRUE(bhr::EnvNumber("BHR_TEST_NUM", f));
    EXPECT_FLOAT_EQ(f, -1.5f);
    SetEnv("BHR_TEST_NUM", "");
}

TEST(Env, FlagOffValues)
{
    SetEnv("BHR_TEST_FLAG", "0");
    EXPECT_FALSE(bhr::EnvFlag("BHR_TEST_FLAG"));
    SetEnv("BHR_TEST_FLAG", "off");
    EXPECT_FALSE(bhr::EnvFlag("BHR_TEST_FLAG"));
    SetEnv("BHR_TEST_FLAG", "1");
    EXPECT_TRUE(bhr::EnvFlag("BHR_TEST_FLAG"));
    SetEnv("BHR_TEST_FLAG", "");
}

TEST(Env, OptionalFlagKeepsDefaultWhenUnset)
{
    bool on = true;
    SetEnv("BHR_TEST_FLAG", "");
    EXPECT_FALSE(bhr::EnvFlag("BHR_TEST_FLAG", on));
    EXPECT_TRUE(on);
    SetEnv("BHR_TEST_FLAG", "0");
    EXPECT_TRUE(bhr::EnvFlag("BHR_TEST_FLAG", on));
    EXPECT_FALSE(on);
    SetEnv("BHR_TEST_FLAG", "yes");
    EXPECT_TRUE(bhr::EnvFlag("BHR_TEST_FLAG", on));
    EXPECT_TRUE(on);
    SetEnv("BHR_TEST_FLAG", "");
}

TEST(Env, StringIsNullWhenUnsetOrEmpty)
{
    SetEnv("BHR_TEST_STR", "");
    EXPECT_EQ(bhr::EnvString("BHR_TEST_STR"), nullptr);
    SetEnv("BHR_TEST_STR", "sim");
    ASSERT_NE(bhr::EnvString("BHR_TEST_STR"), nullptr);
    EXPECT_STREQ(bhr::EnvString("BHR_TEST_STR"), "sim");
    SetEnv("BHR_TEST_STR", "");
}

TEST(Env, NumberListsLikeSscanf)
{
    double v[5] = {};
    SetEnv("BHR_TEST_LIST", "1920,1080");
    EXPECT_EQ(bhr::EnvNumbers("BHR_TEST_LIST", v, 2), 2);
    EXPECT_DOUBLE_EQ(v[0], 1920.0);
    EXPECT_DOUBLE_EQ(v[1], 1080.0);
    SetEnv("BHR_TEST_LIST", "640x480");
    EXPECT_EQ(bhr::EnvNumbers("BHR_TEST_LIST", v, 2), 2);
    EXPECT_DOUBLE_EQ(v[1], 480.0);
    SetEnv("BHR_TEST_LIST", "178, -12.5 ,3");
    EXPECT_EQ(bhr::EnvNumbers("BHR_TEST_LIST", v, 5), 3);
    EXPECT_DOUBLE_EQ(v[1], -12.5);
    EXPECT_DOUBLE_EQ(v[2], 3.0);
    SetEnv("BHR_TEST_LIST", "2,abc,4");           // stops at the first malformed number
    EXPECT_EQ(bhr::EnvNumbers("BHR_TEST_LIST", v, 5), 1);
    SetEnv("BHR_TEST_LIST", "1,2,3");             // never more than asked for
    EXPECT_EQ(bhr::EnvNumbers("BHR_TEST_LIST", v, 2), 2);
    SetEnv("BHR_TEST_LIST", "");
    EXPECT_EQ(bhr::EnvNumbers("BHR_TEST_LIST", v, 2), 0);
}
