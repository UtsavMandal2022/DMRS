#include "test.hpp"

int main() {
    for (auto& c : tt::registry()) {
        const int before = tt::failures();
        c.fn();
        std::printf("%s %s\n", tt::failures() == before ? "ok  " : "FAIL", c.name);
    }
    std::printf("\n%zu tests, %d failed checks\n", tt::registry().size(), tt::failures());
    return tt::failures() == 0 ? 0 : 1;
}
