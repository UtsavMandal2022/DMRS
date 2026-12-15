#include "test.hpp"
#include <cstring>

#include "tr/model/gbdt.hpp"

using namespace tr;

TEST(gbdt_predict) {
    // Two stumps on feature 0 and feature 1.
    const char* text =
        "gbdt 1\nfeatures 2\nbase 0.5\ntrees 2\n"
        "tree 3\n0 1.0 1 2 0\n-1 0 0 0 -1.0\n-1 0 0 0 2.0\n"
        "tree 3\n1 0.0 1 2 0\n-1 0 0 0 0.25\n-1 0 0 0 -0.25\n";
    const Gbdt m = Gbdt::from_string(text);
    CHECK_EQ(m.num_trees(), size_t(2));
    const float a[2] = {0.5f, -1.0f};
    const float b[2] = {1.5f, 3.0f};
    CHECK(m.predict(a) == 0.5f - 1.0f + 0.25f);
    CHECK(m.predict(b) == 0.5f + 2.0f - 0.25f);
    bool threw = false;
    try { Gbdt::from_string("gbdt 1\nfeatures 1\nbase 0\ntrees 1\ntree 1\n5 0 0 0 0\n"); } catch (...) { threw = true; }
    CHECK(threw);
}

#include <string>

#include "tr/util/rng.hpp"

namespace {
// Random binary tree in the text format, nodes listed parent before child.
void random_tree(tr::Rng& rng, std::string& out, int max_depth, int features) {
    struct N { int f; float thr; int l, r; float v; };
    std::vector<N> nodes;
    std::vector<std::pair<int, int>> frontier{{0, 0}};
    nodes.push_back({});
    while (!frontier.empty()) {
        auto [i, d] = frontier.back();
        frontier.pop_back();
        if (d >= max_depth || rng.chance(0.3)) {
            nodes[size_t(i)] = {-1, 0, 0, 0, float(rng.uniform() - 0.5)};
            continue;
        }
        const int l = int(nodes.size()), r = l + 1;
        nodes.push_back({});
        nodes.push_back({});
        nodes[size_t(i)] = {int(rng.below(uint64_t(features))), float(rng.uniform() * 2 - 1), l, r, 0};
        frontier.push_back({l, d + 1});
        frontier.push_back({r, d + 1});
    }
    out += "tree " + std::to_string(nodes.size()) + "\n";
    for (const auto& n : nodes)
        out += std::to_string(n.f) + " " + std::to_string(n.thr) + " " + std::to_string(n.l) + " " +
               std::to_string(n.r) + " " + std::to_string(n.v) + "\n";
}
}  // namespace

TEST(gbdt_interleaved_matches_reference) {
    tr::Rng rng(7);
    for (int trees : {1, 7, 15, 16, 17, 37, 100}) {
        std::string text = "gbdt 1\nfeatures 4\nbase 0.125\ntrees " + std::to_string(trees) + "\n";
        for (int t = 0; t < trees; ++t) random_tree(rng, text, 1 + int(rng.below(6)), 4);
        const Gbdt m = Gbdt::from_string(text);
        for (int i = 0; i < 2000; ++i) {
            float x[4];
            for (float& v : x) v = float(rng.uniform() * 2.4 - 1.2);
            if (i % 50 == 0) x[0] = std::stof(std::to_string(0.5f));  // values near thresholds
            const float a = m.predict(x), b = m.predict_reference(x);
            CHECK(std::memcmp(&a, &b, sizeof a) == 0);
        }
    }
}
