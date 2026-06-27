#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <utility>

namespace openocean::concurrency {

class PauseToken {
public:
    PauseToken() : state_(std::make_shared<State>()) {}

    [[nodiscard]] bool is_pause_requested() const noexcept {
        return state_->pause_requested.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool is_resume_requested() const noexcept {
        return state_->resume_requested.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::string reason() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->reason;
    }

    [[nodiscard]] std::string checkpoint_id() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->checkpoint_id;
    }

private:
    struct State {
        std::atomic<bool> pause_requested{false};
        std::atomic<bool> resume_requested{false};
        mutable std::mutex mutex;
        std::string reason;
        std::string checkpoint_id;
    };

    explicit PauseToken(std::shared_ptr<State> state) : state_(std::move(state)) {}

    std::shared_ptr<State> state_;

    friend class PauseTokenSource;
};

class PauseTokenSource {
public:
    PauseTokenSource() : state_(std::make_shared<PauseToken::State>()) {}

    [[nodiscard]] PauseToken token() const noexcept {
        return PauseToken(state_);
    }

    void request_pause(std::string reason = {}) {
        {
            std::lock_guard<std::mutex> lock(state_->mutex);
            state_->reason = std::move(reason);
        }
        state_->resume_requested.store(false, std::memory_order_release);
        state_->pause_requested.store(true, std::memory_order_release);
    }

    void request_resume() noexcept {
        state_->pause_requested.store(false, std::memory_order_release);
        state_->resume_requested.store(true, std::memory_order_release);
    }

    [[nodiscard]] bool is_pause_requested() const noexcept {
        return state_->pause_requested.load(std::memory_order_acquire);
    }

    [[nodiscard]] bool is_resume_requested() const noexcept {
        return state_->resume_requested.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::string reason() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->reason;
    }

    void set_checkpoint_id(std::string checkpoint_id) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->checkpoint_id = std::move(checkpoint_id);
    }

    [[nodiscard]] std::string checkpoint_id() const {
        std::lock_guard<std::mutex> lock(state_->mutex);
        return state_->checkpoint_id;
    }

private:
    std::shared_ptr<PauseToken::State> state_;
};

}  // namespace openocean::concurrency
