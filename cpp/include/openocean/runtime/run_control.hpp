#pragma once

#include "openocean/concurrency/cancellation_token.hpp"
#include "openocean/concurrency/pause_token.hpp"

#include <string>
#include <utility>

namespace openocean::runtime {

class RunControl {
public:
    [[nodiscard]] concurrency::CancellationToken cancellation_token() const noexcept {
        return cancel_source_.token();
    }

    [[nodiscard]] concurrency::PauseToken pause_token() const noexcept {
        return pause_source_.token();
    }

    void request_cancel() noexcept {
        cancel_source_.cancel();
        pause_source_.request_resume();
    }

    void request_pause(std::string reason = {}) {
        if (cancel_source_.is_cancelled()) return;
        pause_source_.request_pause(std::move(reason));
    }

    void request_resume() noexcept {
        pause_source_.request_resume();
    }

    [[nodiscard]] bool cancel_requested() const noexcept {
        return cancel_source_.is_cancelled();
    }

    [[nodiscard]] bool pause_requested() const noexcept {
        return !cancel_source_.is_cancelled() && pause_source_.is_pause_requested();
    }

    [[nodiscard]] bool resume_requested() const noexcept {
        return pause_source_.is_resume_requested();
    }

    [[nodiscard]] std::string pause_reason() const {
        return pause_source_.reason();
    }

    void set_checkpoint_id(std::string checkpoint_id) {
        pause_source_.set_checkpoint_id(std::move(checkpoint_id));
    }

    [[nodiscard]] std::string checkpoint_id() const {
        return pause_source_.checkpoint_id();
    }

private:
    concurrency::CancellationTokenSource cancel_source_;
    concurrency::PauseTokenSource pause_source_;
};

}  // namespace openocean::runtime
