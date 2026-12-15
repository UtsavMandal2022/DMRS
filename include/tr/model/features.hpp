#pragma once
// Order-book features for the in-path model. Computed from the live L3 book
// plus a little per-symbol trade-flow state that the engine updates on every
// execution. All inputs are integers; conversion to float happens here.
#include <array>

#include "tr/book/order_book.hpp"

namespace tr {

inline constexpr size_t kNumFeatures = 6;
using FeatureVec = std::array<float, kNumFeatures>;

inline constexpr const char* kFeatureNames[kNumFeatures] = {
    "spread_cents", "imbalance_l1", "imbalance_l3", "microprice_offset_cents",
    "last_trade_sign", "signed_flow_ewma",
};

struct FlowState {
    float last_trade_sign = 0;  // +1: buyer-initiated (hit the ask), -1: seller-initiated
    float flow_ewma = 0;        // EWMA of signed executed shares / 100

    void on_exec(Side resting_side, Qty qty) {
        const float sign = resting_side == Side::Sell ? 1.0f : -1.0f;
        last_trade_sign = sign;
        const float x = sign * float(qty) * 0.01f;
        flow_ewma = 0.9f * flow_ewma + 0.1f * x;
    }
};

// Returns false if the book is one-sided (features undefined).
inline bool compute_features(const OrderBook& b, const FlowState& flow, FeatureVec& out) {
    if (!b.has_bid() || !b.has_ask()) return false;
    const float bid = float(b.best_bid()), ask = float(b.best_ask());
    const float bq = float(b.best_bid_qty()), aq = float(b.best_ask_qty());
    float bq3 = 0, aq3 = 0;
    for (size_t i = 0; i < 3 && i < b.level_count(Side::Buy); ++i) bq3 += float(b.level(Side::Buy, i).qty);
    for (size_t i = 0; i < 3 && i < b.level_count(Side::Sell); ++i) aq3 += float(b.level(Side::Sell, i).qty);
    const float mid = 0.5f * (bid + ask);
    const float micro = (ask * bq + bid * aq) / (bq + aq);
    out[0] = (ask - bid) * 0.01f;
    out[1] = (bq - aq) / (bq + aq);
    out[2] = (bq3 - aq3) / (bq3 + aq3);
    out[3] = (micro - mid) * 0.01f;
    out[4] = flow.last_trade_sign;
    out[5] = flow.flow_ewma;
    return true;
}

}  // namespace tr
