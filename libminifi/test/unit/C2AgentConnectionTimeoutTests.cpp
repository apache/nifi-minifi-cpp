// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "Defaults.h"
#include "c2/C2Agent.h"
#include "c2/C2ExitCodes.h"
#include "properties/Configure.h"
#include "unit/Catch.h"
#include "unit/TestBase.h"
#include "unit/TestUtils.h"
#include "utils/Environment.h"
#include "utils/file/FileSystem.h"

using namespace std::literals::chrono_literals;

namespace org::apache::nifi::minifi::test {

class C2AgentConnectionTimeoutTestFixture {
 public:
  C2AgentConnectionTimeoutTestFixture() {
    LogTestController::getInstance().reset();
    LogTestController::getInstance().setTrace<c2::C2Agent>();
    LogTestController::getInstance().setDebug<c2::C2DisconnectedSinceFile>();
    configuration_->set(Configuration::nifi_c2_agent_heartbeat_period, "100 ms");
    minifi::utils::Environment::setEnvironmentVariable(std::string{MINIFI_HOME_ENV_KEY}.c_str(), minifi_home_.string().c_str());
  }

  C2AgentConnectionTimeoutTestFixture(C2AgentConnectionTimeoutTestFixture&&) = delete;
  C2AgentConnectionTimeoutTestFixture(const C2AgentConnectionTimeoutTestFixture&) = delete;
  C2AgentConnectionTimeoutTestFixture& operator=(C2AgentConnectionTimeoutTestFixture&&) = delete;
  C2AgentConnectionTimeoutTestFixture& operator=(const C2AgentConnectionTimeoutTestFixture&) = delete;

  ~C2AgentConnectionTimeoutTestFixture() {
    if (agent_) {
      agent_->stop();
    }
    LogTestController::getInstance().reset();
    minifi::utils::Environment::unsetEnvironmentVariable(std::string{MINIFI_HOME_ENV_KEY}.c_str());
  }

  void writeC2DisconnectedSinceFile(std::string_view content) const {
    std::ofstream{c2_disconnected_since_file_path_} << content;
  }

  void startAgent() {
    agent_ = std::make_unique<c2::C2Agent>(configuration_,
        std::weak_ptr<state::response::NodeReporter>{},
        std::make_shared<minifi::utils::file::FileSystem>(),
        [this](ShutdownType shutdown_type, std::optional<int32_t> exit_code) {
          last_shutdown_type_ = shutdown_type;
          last_exit_code_ = exit_code.value_or(0);
          ++shutdown_request_count_;
        },
        nullptr);
    agent_->initialize(nullptr, nullptr, nullptr);
    agent_->start();
  }

 protected:
  TestController test_controller_;
  std::filesystem::path minifi_home_ = test_controller_.createTempDirectory();
  std::filesystem::path c2_disconnected_since_file_path_ = minifi_home_ / c2::C2DisconnectedSinceFile::FileName;
  std::shared_ptr<Configure> configuration_ = std::make_shared<ConfigureImpl>();
  std::atomic<int> shutdown_request_count_{0};
  std::atomic<ShutdownType> last_shutdown_type_{ShutdownType::RESTART};
  std::atomic<int32_t> last_exit_code_{0};
  std::unique_ptr<c2::C2Agent> agent_;
};

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "No shutdown is requested when the C2 connection timeout is not set", "[c2connectiontimeout]") {
  startAgent();
  REQUIRE(LogTestController::getInstance().contains("Performing heartbeat", 1s));
  std::this_thread::sleep_for(1s);
  REQUIRE(shutdown_request_count_ == 0);
  CHECK_FALSE(std::filesystem::exists(c2_disconnected_since_file_path_));
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "C2 connection timeout of 0 disables the C2 connection timeout", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "0 sec");
  startAgent();
  REQUIRE(LogTestController::getInstance().contains("Performing heartbeat", 1s));
  std::this_thread::sleep_for(1s);
  REQUIRE(shutdown_request_count_ == 0);
  REQUIRE_FALSE(LogTestController::getInstance().contains("Failed to parse C2 configuration parameter", 0ms));
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Invalid C2 connection timeout disables the C2 connection timeout", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "abc");
  startAgent();
  REQUIRE(LogTestController::getInstance().contains("Failed to parse C2 configuration parameter 'nifi.c2.connection.timeout': 'abc'", 1s));
  std::this_thread::sleep_for(1s);
  REQUIRE(shutdown_request_count_ == 0);
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "C2 connection timeout shorter than twice the heartbeat period is increased",
    "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "150 ms");
  startAgent();
  REQUIRE(LogTestController::getInstance().contains("C2 connection timeout is less than twice the heartbeat period", 1s));
  REQUIRE(LogTestController::getInstance().contains("Using 200ms as the C2 connection timeout", 1s));
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Failed heartbeats do not prevent the C2 connection timeout", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "300 ms");
  startAgent();
  REQUIRE(utils::verifyEventHappenedInPollTime(3s, [&] { return shutdown_request_count_ > 0; }, 10ms));
  REQUIRE(LogTestController::getInstance().contains("Performing heartbeat", 0ms));
  std::this_thread::sleep_for(500ms);
  REQUIRE(shutdown_request_count_ == 1);
  CHECK(last_shutdown_type_ == ShutdownType::SHUTDOWN);
  CHECK(last_exit_code_ == c2::C2_CONNECTION_TIMEOUT_EXIT_CODE);
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Stopping the C2 agent stops the C2 connection timeout check", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "300 ms");
  startAgent();
  agent_->stop();
  std::this_thread::sleep_for(600ms);
  REQUIRE(shutdown_request_count_ == 0);
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "The C2 disconnection time is persisted on startup", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "1 min");
  const auto before_start = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  startAgent();

  const auto persisted = c2::C2DisconnectedSinceFile{}.read();
  REQUIRE(persisted);
  CHECK(*persisted >= before_start);
  CHECK(*persisted <= std::chrono::system_clock::now());
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Persisted C2 disconnection time older than the timeout causes shutdown after the first heartbeat",
    "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "10 min");
  const auto persisted = std::chrono::system_clock::now() - 1h;
  c2::C2DisconnectedSinceFile{}.write(persisted);
  startAgent();

  REQUIRE(utils::verifyEventHappenedInPollTime(3s, [&] { return shutdown_request_count_ > 0; }, 10ms));
  CHECK(last_shutdown_type_ == ShutdownType::SHUTDOWN);
  CHECK(last_exit_code_ == c2::C2_CONNECTION_TIMEOUT_EXIT_CODE);
  CHECK(c2::C2DisconnectedSinceFile{}.read() == std::chrono::floor<std::chrono::seconds>(persisted));
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Persisted C2 disconnection time shortens the remaining timeout", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "5 sec");
  c2::C2DisconnectedSinceFile{}.write(std::chrono::system_clock::now() - 2s);
  startAgent();

  std::this_thread::sleep_for(1s);
  REQUIRE(shutdown_request_count_ == 0);
  REQUIRE(utils::verifyEventHappenedInPollTime(4s, [&] { return shutdown_request_count_ > 0; }, 10ms));
  CHECK(last_exit_code_ == c2::C2_CONNECTION_TIMEOUT_EXIT_CODE);
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Restarting the C2 agent does not reset the C2 connection timeout", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "3 sec");
  startAgent();
  std::this_thread::sleep_for(2s);
  agent_->stop();
  REQUIRE(shutdown_request_count_ == 0);

  startAgent();
  REQUIRE(utils::verifyEventHappenedInPollTime(2s, [&] { return shutdown_request_count_ > 0; }, 10ms));
  CHECK(last_exit_code_ == c2::C2_CONNECTION_TIMEOUT_EXIT_CODE);
}

TEST_CASE_METHOD(C2AgentConnectionTimeoutTestFixture, "Invalid persisted C2 disconnection time is replaced", "[c2connectiontimeout]") {
  configuration_->set(Configuration::nifi_c2_connection_timeout, "1 min");
  writeC2DisconnectedSinceFile("yesterday");
  const auto before_start = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  startAgent();

  REQUIRE(LogTestController::getInstance().contains("Invalid unix timestamp 'yesterday'", 1s));
  const auto persisted = c2::C2DisconnectedSinceFile{}.read();
  REQUIRE(persisted);
  CHECK(*persisted >= before_start);
  CHECK(*persisted <= std::chrono::system_clock::now());
}

}  // namespace org::apache::nifi::minifi::test
