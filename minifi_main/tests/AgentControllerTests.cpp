// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include <thread>

#include "unit/Catch.h"
#include "AgentController.h"

namespace minifi = org::apache::nifi::minifi;

TEST_CASE("Each restart request is consumed once") {
  minifi::AgentController controller;
  CHECK_FALSE(controller.consumeRestart());
  for (int i = 0; i < 2; ++i) {
    REQUIRE(controller.requestRestart());
    CHECK_FALSE(controller.requestRestart());
    controller.waitForStop();
    REQUIRE(controller.consumeRestart());
    CHECK_FALSE(controller.consumeRestart());
    CHECK(controller.exitCode() == 0);
  }
}

TEST_CASE("Shutdown during unload takes precedence over a pending restart") {
  minifi::AgentController controller;
  REQUIRE(controller.requestRestart());
  controller.waitForStop();
  REQUIRE(controller.requestShutdown(42));
  CHECK_FALSE(controller.consumeRestart());
  CHECK_FALSE(controller.requestRestart());
  CHECK_FALSE(controller.requestShutdown());
  CHECK(controller.exitCode() == 42);
}

TEST_CASE("A shutdown without an exit code wakes the agent and exits successfully") {
  minifi::AgentController controller;
  std::thread requester([&controller] { controller.requestShutdown(); });
  controller.waitForStop();
  requester.join();
  CHECK_FALSE(controller.consumeRestart());
  CHECK(controller.exitCode() == 0);
}
