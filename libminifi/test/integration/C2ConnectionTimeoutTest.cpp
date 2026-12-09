// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include <atomic>
#include <string>

#include "c2/C2Agent.h"
#include "c2/C2ExitCodes.h"
#include "Defaults.h"
#include "integration/HTTPIntegrationBase.h"
#include "integration/ServerAwareHandler.h"
#include "properties/Configuration.h"
#include "unit/Catch.h"
#include "unit/TestBase.h"
#include "unit/TestUtils.h"
#include "utils/Environment.h"

using namespace std::literals::chrono_literals;

namespace org::apache::nifi::minifi::test {

class FailingHeartbeatHandler : public ServerAwareHandler {
 public:
  bool handlePost(CivetServer* /*server*/, struct mg_connection* conn) override {
    ++heartbeat_count_;
    if (fail_) {
      mg_printf(conn, "HTTP/1.1 500 Internal Server Error\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
    } else {
      static const std::string response = R"({"operation": "heartbeat", "requested_operations": []})";
      mg_printf(conn, "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: %lu\r\nConnection: close\r\n\r\n", response.length());
      mg_printf(conn, "%s", response.c_str());
    }
    return true;
  }

  std::atomic<bool> fail_{false};
  std::atomic<int> heartbeat_count_{0};
};

class VerifyC2ConnectionTimeout : public VerifyC2Base {
 public:
  VerifyC2ConnectionTimeout(const std::filesystem::path& test_file_path, FailingHeartbeatHandler& handler)
    : VerifyC2Base(test_file_path),
      handler_(handler) {
  }

  VerifyC2ConnectionTimeout(VerifyC2ConnectionTimeout&&) = delete;
  VerifyC2ConnectionTimeout(const VerifyC2ConnectionTimeout&) = delete;
  VerifyC2ConnectionTimeout& operator=(VerifyC2ConnectionTimeout&&) = delete;
  VerifyC2ConnectionTimeout& operator=(const VerifyC2ConnectionTimeout&) = delete;

  ~VerifyC2ConnectionTimeout() override {
    minifi::utils::Environment::unsetEnvironmentVariable(std::string{MINIFI_HOME_ENV_KEY}.c_str());
  }

  void testSetup() override {
    minifi::utils::Environment::setEnvironmentVariable(std::string{MINIFI_HOME_ENV_KEY}.c_str(), minifi_home_.string().c_str());
    LogTestController::getInstance().setDebug<minifi::c2::C2Agent>();
    VerifyC2Base::testSetup();
  }

  void configureC2() override {
    VerifyC2Base::configureC2();
    configuration->set(minifi::Configuration::nifi_c2_agent_heartbeat_period, "100 ms");
    configuration->set(minifi::Configuration::nifi_c2_connection_timeout, "1 sec");
  }

  void runAssertions() override {
    // successful heartbeats keep the agent alive well past the connection timeout
    std::this_thread::sleep_for(3s);
    REQUIRE(handler_.heartbeat_count_ > 0);
    REQUIRE(shutdown_requested_count_ == 0);
    CHECK_FALSE(c2DisconnectedSinceFileExists());

    handler_.fail_ = true;
    REQUIRE(utils::verifyEventHappenedInPollTime(5s, [&] { return shutdown_requested_count_ > 0; }));
    CHECK(shutdown_requested_count_ == 1);
    CHECK(last_shutdown_exit_code_ == minifi::c2::C2_CONNECTION_TIMEOUT_EXIT_CODE);
    CHECK(utils::verifyLogLinePresenceInPollTime(1s, "C2 connection timeout exceeded, shutting down..."));
    CHECK(c2DisconnectedSinceFileExists());
  }

 private:
  [[nodiscard]] bool c2DisconnectedSinceFileExists() const {
    return std::filesystem::exists(minifi_home_ / minifi::c2::C2DisconnectedSinceFile::FileName);
  }

  TestController test_controller_;
  std::filesystem::path minifi_home_ = test_controller_.createTempDirectory();
  FailingHeartbeatHandler& handler_;
};

TEST_CASE("C2 agent requests shutdown when the C2 server stops responding successfully", "[c2test]") {
  FailingHeartbeatHandler handler;
  VerifyC2ConnectionTimeout harness(std::filesystem::path(TEST_RESOURCES) / "TestEmpty.yml", handler);
  harness.setUrl("http://localhost:0/heartbeat", &handler);
  harness.run();
}

}  // namespace org::apache::nifi::minifi::test
