#pragma once
// Fixed-memory latency histogram in raw ticks. Exact counts up to 4096 ticks,
// then log-bucketed (~1.5% relative error) up to 2^40. No allocation after
// construction, so recording is safe inside the measured loop.
#include <array>
#include <cmath>
#include <cstdint>

namespace tr {

class Histogram {
public:
    void record(uint64_t t) {
        ++count_;
        sum_ += t;
        if (t > max_) max_ = t;
        if (t < kLinear) { ++linear_[t]; return; }
        ++log_[log_bucket(t)];
    }
    uint64_t count() const { return count_; }
    uint64_t max() const { return max_; }
    double mean() const { return count_ ? double(sum_) / double(count_) : 0.0; }

    // Value (in ticks) at quantile q in [0,1].
    double quantile(double q) const {
        if (count_ == 0) return 0;
        const uint64_t target = uint64_t(std::ceil(q * double(count_)));
        uint64_t seen = 0;
        for (uint64_t i = 0; i < kLinear; ++i) {
            seen += linear_[i];
            if (seen >= target) return double(i);
        }
        for (size_t b = 0; b < log_.size(); ++b) {
            seen += log_[b];
            if (seen >= target) return bucket_value(b);
        }
        return double(max_);
    }

    void merge(const Histogram& o) {
        for (size_t i = 0; i < linear_.size(); ++i) linear_[i] += o.linear_[i];
        for (size_t i = 0; i < log_.size(); ++i) log_[i] += o.log_[i];
        count_ += o.count_;
        sum_ += o.sum_;
        if (o.max_ > max_) max_ = o.max_;
    }

private:
    static constexpr uint64_t kLinear = 4096;
    static constexpr int kSub = 64;  // sub-buckets per power of two
    static size_t log_bucket(uint64_t t) {
        int e = 63 - __builtin_clzll(t);                 // >= 12
        if (e > 40) e = 40;                              // clamp: saturate the last bucket
        const int sub = int((t >> (e - 6)) & (kSub - 1));  // next 6 bits
        return size_t((e - 12) * kSub + sub);
    }
    static double bucket_value(size_t b) {
        const int e = int(b / kSub) + 12;
        const int sub = int(b % kSub);
        return std::ldexp(1.0 + (sub + 0.5) / kSub, e);
    }
    std::array<uint64_t, kLinear> linear_{};
    std::array<uint64_t, 29 * kSub> log_{};
    uint64_t count_ = 0, sum_ = 0, max_ = 0;
};

}  // namespace tr
