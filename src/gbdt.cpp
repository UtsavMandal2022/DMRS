#include "tr/model/gbdt.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace tr {

Gbdt Gbdt::load(const std::string& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open model " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    return from_string(ss.str());
}

Gbdt Gbdt::from_string(const std::string& text) {
    std::istringstream in(text);
    std::string tok;
    int version = 0;
    size_t trees = 0;
    Gbdt m;
    auto expect = [&](const char* want) {
        if (!(in >> tok) || tok != want) throw std::runtime_error(std::string("gbdt: expected ") + want);
    };
    expect("gbdt");
    in >> version;
    if (version != 1) throw std::runtime_error("gbdt: unsupported version");
    expect("features");
    in >> m.num_features_;
    expect("base");
    in >> m.base_;
    expect("trees");
    in >> trees;
    std::vector<int32_t> tree_depth;
    for (size_t t = 0; t < trees; ++t) {
        expect("tree");
        size_t n = 0;
        in >> n;
        const int32_t offset = int32_t(m.nodes_.size());
        m.roots_.push_back(offset);
        for (size_t k = 0; k < n; ++k) {
            int32_t feat, left, right;
            float thr, value;
            if (!(in >> feat >> thr >> left >> right >> value)) throw std::runtime_error("gbdt: bad node");
            Node node{};
            const int32_t self = offset + int32_t(k);
            if (feat < 0) {
                node.feature = 0;
                node.threshold = value;
                node.left = node.right = self;
            } else {
                if (size_t(feat) >= m.num_features_ || left < 0 || right < 0 || size_t(left) >= n ||
                    size_t(right) >= n || size_t(left) == k || size_t(right) == k)
                    throw std::runtime_error("gbdt: node out of range");
                node.feature = feat;
                node.threshold = thr;
                node.left = offset + left;
                node.right = offset + right;
            }
            m.nodes_.push_back(node);
        }
        // Depth (number of steps from root to the deepest leaf). Bounded by n,
        // which also rejects cyclic trees.
        std::vector<std::pair<int32_t, int32_t>> stack{{offset, 0}};
        int32_t depth = 0;
        size_t visited = 0;
        while (!stack.empty()) {
            const auto [i, d] = stack.back();
            stack.pop_back();
            if (++visited > n) throw std::runtime_error("gbdt: tree is not a tree");
            const Node& nd = m.nodes_[size_t(i)];
            if (nd.is_leaf(i)) { depth = std::max(depth, d); continue; }
            stack.push_back({nd.left, d + 1});
            stack.push_back({nd.right, d + 1});
        }
        tree_depth.push_back(depth);
    }
    for (size_t t = 0; t + kLanes <= tree_depth.size(); t += kLanes)
        m.group_depth_.push_back(*std::max_element(tree_depth.begin() + long(t), tree_depth.begin() + long(t + kLanes)));
    return m;
}

}  // namespace tr
