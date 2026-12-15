#pragma once
// Gradient-boosted tree ensemble evaluator for in-path inference.
//
// All trees are flattened into one contiguous node array (16 bytes/node), so
// a prediction is a few dozen dependent loads from one or two cache lines per
// tree and no allocation. Leaf values are summed in a fixed order; with
// -ffp-contract=off (set in CMake) the result is bit-identical across
// platforms, so model outputs can safely drive strategy decisions without
// breaking determinism.
//
// Text format (written by tools/train_model.py):
//   gbdt 1
//   features <n>
//   base <float>
//   trees <t>
//   tree <num_nodes>
//   <feature> <threshold> <left> <right> <value>     one line per node;
//   ...                                              feature -1 marks a leaf.
#include <cstdint>
#include <string>
#include <vector>

namespace tr {

class Gbdt {
public:
    // Leaves point to themselves on both sides and keep their output in
    // `threshold`, so a traversal can run a fixed number of steps without
    // checking for leaves: once it reaches a leaf it stays there.
    struct Node {
        int32_t feature;   // internal: feature index; leaf: 0
        float threshold;   // internal: go left if x[feature] <= threshold; leaf: output value
        int32_t left;      // absolute node index (leaf: itself)
        int32_t right;     // absolute node index (leaf: itself)
        bool is_leaf(int32_t self) const { return left == self && right == self; }
    };
    static_assert(sizeof(Node) == 16);

    static Gbdt load(const std::string& path);
    static Gbdt from_string(const std::string& text);

    // Trees are walked kLanes at a time with branch-free steps: the walks are
    // independent, so their dependent loads overlap instead of serialising,
    // and there are no data-dependent branches to mispredict. Leaf values are
    // still added in tree order, so the result is bit-identical to
    // predict_reference().
    static constexpr size_t kLanes = 16;

    float predict(const float* x) const {
        float sum = base_;
        const Node* nodes = nodes_.data();
        const size_t T = roots_.size();
        size_t t = 0;
        for (size_t g = 0; t + kLanes <= T; t += kLanes, ++g) {
            int32_t idx[kLanes];
            for (size_t k = 0; k < kLanes; ++k) idx[k] = roots_[t + k];
            for (int s = 0; s < group_depth_[g]; ++s) {
                for (size_t k = 0; k < kLanes; ++k) {
                    const Node& n = nodes[idx[k]];
                    const int32_t go_left = x[n.feature] <= n.threshold;
                    idx[k] = n.right + go_left * (n.left - n.right);
                }
            }
            for (size_t k = 0; k < kLanes; ++k) sum += nodes[idx[k]].threshold;
        }
        for (; t < T; ++t) sum += walk(roots_[t], x);
        return sum;
    }

    // Plain one-tree-at-a-time traversal; the definition predict() must match.
    float predict_reference(const float* x) const {
        float sum = base_;
        for (const int32_t root : roots_) sum += walk(root, x);
        return sum;
    }

    size_t num_features() const { return num_features_; }
    size_t num_trees() const { return roots_.size(); }
    size_t num_nodes() const { return nodes_.size(); }
    bool empty() const { return roots_.empty(); }

private:
    float walk(int32_t i, const float* x) const {
        const Node* nodes = nodes_.data();
        while (!nodes[i].is_leaf(i)) {
            const Node& n = nodes[i];
            i = x[n.feature] <= n.threshold ? n.left : n.right;
        }
        return nodes[i].threshold;
    }

    std::vector<Node> nodes_;
    std::vector<int32_t> group_depth_;  // max depth of each full group of kLanes trees
    std::vector<int32_t> roots_;
    size_t num_features_ = 0;
    float base_ = 0;
};

}  // namespace tr
