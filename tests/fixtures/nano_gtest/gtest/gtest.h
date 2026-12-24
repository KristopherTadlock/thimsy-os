// The part of GoogleTest that Nano's host tests use (TEST, TEST_F with a ::testing::Test fixture,
// EXPECT_* and ASSERT_*, GTEST_SKIP, SCOPED_TRACE, a message streamed after a check), so tests/unit/test_nano_units.py
// can build and run them with plain g++. Main is defined here too: include this from one file per
// program.
#pragma once

#include <cmath>
#include <cstring>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace testing {

struct TestInfo {
    const char* name;
    void (*body)();
};

inline std::vector<TestInfo>& registry() {
    static std::vector<TestInfo> tests;
    return tests;
}

inline int& failures() {
    static int n = 0;
    return n;
}

struct Registrar {
    Registrar(const char* name, void (*body)()) { registry().push_back({name, body}); }
};

class Message {
public:
    template <class T>
    Message& operator<<(const T& v) {
        text_ << v;
        return *this;
    }
    std::string str() const { return text_.str(); }

private:
    std::ostringstream text_;
};

// SCOPED_TRACE: what a failed check prints after it while the scope lasts.
inline std::vector<std::string>& traces() {
    static std::vector<std::string> t;
    return t;
}
struct ScopedTrace {
    template <class T>
    ScopedTrace(const char* file, int line, const T& what) {
        std::ostringstream s;
        s << file << ":" << line << ": " << what;
        traces().push_back(s.str());
    }
    ~ScopedTrace() { traces().pop_back(); }
    ScopedTrace(const ScopedTrace&) = delete;
    ScopedTrace& operator=(const ScopedTrace&) = delete;
};

// Reports a failed check; returns void, so an ASSERT can "return helper = Message() << ...".
struct AssertHelper {
    const char* file;
    int line;
    const char* what;
    void operator=(const Message& m) const {
        failures()++;
        std::cerr << file << ":" << line << ": check failed: " << what << " " << m.str() << "\n";
        for (const auto& t : traces()) std::cerr << "  trace: " << t << "\n";
    }
};

// GTEST_SKIP: the rest of the test is not run; it still counts as passed.
struct SkipHelper {
    void operator=(const Message& m) const { std::cout << "[  SKIPPED ] " << m.str() << "\n"; }
};

inline bool strEq(const char* a, const char* b) { return a && b ? strcmp(a, b) == 0 : a == b; }

// A TEST_F fixture: SetUp, the test, then TearDown, on a fresh object for each test.
class Test {
public:
    virtual ~Test() = default;
    void Run() {
        SetUp();
        TestBody();
        TearDown();
    }

protected:
    virtual void SetUp() {}
    virtual void TearDown() {}
    virtual void TestBody() = 0;
};

}  // namespace testing

#define TEST(suite, name)                                                                     \
    static void suite##_##name##_body();                                                      \
    static ::testing::Registrar suite##_##name##_registrar(#suite "." #name, suite##_##name##_body); \
    static void suite##_##name##_body()

#define TEST_F(fixture, name)                                                                         \
    class fixture##_##name##_Test : public fixture {                                                  \
    protected:                                                                                        \
        void TestBody() override;                                                                     \
    };                                                                                                \
    static void fixture##_##name##_run() { fixture##_##name##_Test().Run(); }                         \
    static ::testing::Registrar fixture##_##name##_registrar(#fixture "." #name, fixture##_##name##_run); \
    void fixture##_##name##_Test::TestBody()

#define GTEST_SKIP() return ::testing::SkipHelper() = ::testing::Message()

#define GTEST_SHIM_CAT2_(a, b) a##b
#define GTEST_SHIM_CAT_(a, b) GTEST_SHIM_CAT2_(a, b)
#define SCOPED_TRACE(what) ::testing::ScopedTrace GTEST_SHIM_CAT_(gtest_trace_, __LINE__)(__FILE__, __LINE__, (what))

// A loop that runs once when the check fails, so an "if (x) EXPECT_...;" around it has no dangling else.
#define GTEST_SHIM_CHECK_(cond, text, onFail)                                \
    for (bool gtest_shim_ok_ = !!(cond); !gtest_shim_ok_; gtest_shim_ok_ = true) \
        onFail ::testing::AssertHelper{__FILE__, __LINE__, text} = ::testing::Message()

#define EXPECT_TRUE(c) GTEST_SHIM_CHECK_(!!(c), #c, )
#define EXPECT_FALSE(c) GTEST_SHIM_CHECK_(!(c), "!(" #c ")", )
#define EXPECT_EQ(a, b) GTEST_SHIM_CHECK_((a) == (b), #a " == " #b, )
#define EXPECT_NE(a, b) GTEST_SHIM_CHECK_((a) != (b), #a " != " #b, )
#define EXPECT_STREQ(a, b) GTEST_SHIM_CHECK_(::testing::strEq((a), (b)), #a " streq " #b, )
#define EXPECT_NEAR(a, b, e) GTEST_SHIM_CHECK_(std::fabs((a) - (b)) <= (e), #a " near " #b, )
#define EXPECT_LT(a, b) GTEST_SHIM_CHECK_((a) < (b), #a " < " #b, )
#define EXPECT_LE(a, b) GTEST_SHIM_CHECK_((a) <= (b), #a " <= " #b, )
#define EXPECT_GT(a, b) GTEST_SHIM_CHECK_((a) > (b), #a " > " #b, )
#define EXPECT_GE(a, b) GTEST_SHIM_CHECK_((a) >= (b), #a " >= " #b, )
#define ASSERT_TRUE(c) GTEST_SHIM_CHECK_(!!(c), #c, return)
#define ASSERT_FALSE(c) GTEST_SHIM_CHECK_(!(c), "!(" #c ")", return)
#define ASSERT_EQ(a, b) GTEST_SHIM_CHECK_((a) == (b), #a " == " #b, return)
#define ASSERT_NE(a, b) GTEST_SHIM_CHECK_((a) != (b), #a " != " #b, return)
#define ASSERT_STREQ(a, b) GTEST_SHIM_CHECK_(::testing::strEq((a), (b)), #a " streq " #b, return)
#define ASSERT_LT(a, b) GTEST_SHIM_CHECK_((a) < (b), #a " < " #b, return)
#define ASSERT_LE(a, b) GTEST_SHIM_CHECK_((a) <= (b), #a " <= " #b, return)
#define ASSERT_GT(a, b) GTEST_SHIM_CHECK_((a) > (b), #a " > " #b, return)
#define ASSERT_GE(a, b) GTEST_SHIM_CHECK_((a) >= (b), #a " >= " #b, return)

int main() {
    int failed = 0;
    for (const auto& t : ::testing::registry()) {
        const int before = ::testing::failures();
        t.body();
        const bool ok = ::testing::failures() == before;
        failed += ok ? 0 : 1;
        std::cout << (ok ? "[       OK ] " : "[  FAILED  ] ") << t.name << "\n";
    }
    std::cout << ::testing::registry().size() << " tests, " << failed << " failed\n";
    return failed ? 1 : 0;
}
