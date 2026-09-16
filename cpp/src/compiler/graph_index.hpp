#pragma once
#include <algorithm>
#include <chrono>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include "openocean/compiler/graph_compiler.hpp"
namespace openocean::compiler::detail {
class AnalysisLimit : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
class IndexedGraph {
public:
    const blueprint::Graph& source;
    const std::string& id;
    const std::vector<blueprint::Node>& nodes;
    const std::vector<blueprint::Edge>& edges;
    const blueprint::GraphExecutionModel execution_model;
    const blueprint::GraphControlPolicy& control_policy;
    IndexedGraph(const blueprint::Graph& graph, const CompileOptions& options = {})
        : source(graph),
          id(graph.id),
          nodes(graph.nodes),
          edges(graph.edges),
          execution_model(graph.execution_model),
          control_policy(graph.control_policy),
          cancel_(options.cancellation),
          deadline_(options.analysis_deadline.value_or(
              std::chrono::steady_clock::now() +
              std::chrono::milliseconds(std::min<std::uint64_t>(options.timeout_ms, 86400000)))) {
        if (!options.max_nodes || !options.max_edges || !options.max_analysis_bytes ||
            !options.timeout_ms || options.timeout_ms > 86400000 ||
            nodes.size() > options.max_nodes || edges.size() > options.max_edges)
            throw AnalysisLimit("PerformancePolicy compile node/edge/deadline budget exceeded");
        const auto n = nodes.size();
        // Two bitset lattices plus indexes, adjacency, frontier and temporary vectors.
        if (n > options.max_analysis_bytes / 512 ||
            edges.size() > options.max_analysis_bytes / 512 ||
            n * 512 + edges.size() * 512 > options.max_analysis_bytes ||
            (n && ((n + 63) / 64) >
                      (options.max_analysis_bytes - n * 512 - edges.size() * 512) / 16 / n))
            throw AnalysisLimit("PerformancePolicy compile analysis-memory budget exceeded");
        std::size_t remaining =
            options.max_analysis_bytes - n * 512 - edges.size() * 512 - 16 * n * ((n + 63) / 64);
        const auto charge = [&](std::size_t bytes) {
            if (bytes > remaining)
                throw AnalysisLimit("PerformancePolicy compile pin/index-memory budget exceeded");
            remaining -= bytes;
        };
        for (const auto& node : nodes) {
            check();
            charge(node.id.size());
            for (const auto& pin : node.inputs) {
                check();
                charge(512);
                charge(node.id.size());
                charge(pin.id.size());
            }
            for (const auto& pin : node.outputs) {
                check();
                charge(512);
                charge(node.id.size());
                charge(pin.id.size());
            }
        }
        for (const auto& node : nodes) {
            check();
            node_index_.emplace(node.id, &node);
            for (const auto& pin : node.inputs) {
                check();
                pin_index_.emplace(std::pair(node.id, pin.id), &pin);
            }
            for (const auto& pin : node.outputs) {
                check();
                pin_index_.emplace(std::pair(node.id, pin.id), &pin);
            }
        }
    }
    void check() const {
        if (cancel_.is_cancelled()) throw AnalysisLimit("compilation cancelled");
        if (std::chrono::steady_clock::now() >= deadline_)
            throw AnalysisLimit("PerformancePolicy compile deadline exceeded");
    }
    const blueprint::Node* find_node(const std::string& node) const {
        check();
        auto it = node_index_.find(node);
        return it == node_index_.end() ? nullptr : it->second;
    }
    const blueprint::Pin* find_pin(const std::string& node, const std::string& pin) const {
        check();
        auto it = pin_index_.find({node, pin});
        return it == pin_index_.end() ? nullptr : it->second;
    }
    blueprint::GraphValidationResult validate() const {
        check();
        return source.validate();
    }

private:
    concurrency::CancellationToken cancel_;
    std::chrono::steady_clock::time_point deadline_;
    std::unordered_map<std::string, const blueprint::Node*> node_index_;
    std::map<std::pair<std::string, std::string>, const blueprint::Pin*> pin_index_;
};
class NodeBits {
public:
    NodeBits() = default;
    explicit NodeBits(const std::map<std::string, std::size_t>& indices, bool full = false)
        : indices_(&indices), words_((indices.size() + 63) / 64, full ? UINT64_MAX : 0) {}
    bool contains(const std::string& id) const {
        if (!indices_) return false;
        auto it = indices_->find(id);
        return it != indices_->end() && (words_[it->second / 64] & (1ULL << (it->second % 64)));
    }
    void insert(const std::string& id) {
        auto i = indices_->at(id);
        words_[i / 64] |= 1ULL << (i % 64);
    }
    void erase(const std::string& id) {
        auto i = indices_->at(id);
        words_[i / 64] &= ~(1ULL << (i % 64));
    }
    void intersect(const NodeBits& other) {
        for (std::size_t i = 0; i < words_.size(); ++i) words_[i] &= other.words_[i];
    }
    bool operator==(const NodeBits& other) const { return words_ == other.words_; }

private:
    const std::map<std::string, std::size_t>* indices_{};
    std::vector<std::uint64_t> words_;
};
}  // namespace openocean::compiler::detail
