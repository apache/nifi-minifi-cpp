// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#pragma once

#include <atomic>
#include <cstdint>
#include <optional>

namespace org::apache::nifi::minifi {

class AgentController {
 public:
  bool requestRestart() {
    Request expected{};
    if (!request_.compare_exchange_strong(expected, Request{State::RESTART, 0})) {
      return false;
    }
    request_.notify_all();
    return true;
  }

  bool requestShutdown(std::optional<int32_t> exit_code = std::nullopt) {
    // A shutdown supersedes a pending restart. The first shutdown owns the exit code.
    auto current = request_.load();
    while (current.state != State::SHUTDOWN) {
      if (request_.compare_exchange_weak(current, Request{State::SHUTDOWN, exit_code.value_or(0)})) {
        request_.notify_all();
        return true;
      }
    }
    return false;
  }

  void waitForStop() const {
    request_.wait(Request{});
  }

  /** Start another cycle only if shutdown did not supersede the restart during unload. */
  [[nodiscard]] bool consumeRestart() {
    Request expected{State::RESTART, 0};
    return request_.compare_exchange_strong(expected, Request{});
  }

  [[nodiscard]] int32_t exitCode() const {
    return request_.load().exit_code;
  }

 private:
  enum class State : int32_t { RUNNING, RESTART, SHUTDOWN };
  struct Request {
    State state = State::RUNNING;
    int32_t exit_code = 0;
  };

  static_assert(std::atomic<Request>::is_always_lock_free, "Signal handlers must be able to update a lifecycle request without acquiring a lock");
  std::atomic<Request> request_{Request{}};
};

}  // namespace org::apache::nifi::minifi
