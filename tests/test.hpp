#pragma once
// Minimal self-contained test harness (no external dependency in CI).
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace tt {
struct Case { const char* name; std::function<void()> fn; };
inline std::vector<Case>& registry() { static std::vector<Case> r; return r; }
inline int& failures() { static int f = 0; return f; }
struct Reg { Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); } };
}  // namespace tt

#define TT_CAT2(a, b) a##b
#define TT_CAT(a, b) TT_CAT2(a, b)
#define TEST(name)                                              \
    static void name();                                         \
    static tt::Reg TT_CAT(reg_, name)(#name, name);             \
    static void name()
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            ++tt::failures();                                                          \
        }                                                                              \
    } while (0)
#define CHECK_EQ(a, b)                                                                      \
    do {                                                                                    \
        const auto va_ = (a); const auto vb_ = (b);                                         \
        if (!(va_ == vb_)) {                                                                \
            std::printf("  FAIL %s:%d: %s == %s (%s vs %s)\n", __FILE__, __LINE__, #a, #b, \
                        std::to_string(va_).c_str(), std::to_string(vb_).c_str());          \
            ++tt::failures();                                                               \
        }                                                                                   \
    } while (0)
