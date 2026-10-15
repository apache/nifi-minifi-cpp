// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <thread>

#include "core/Core.h"
#include "core/repository/AtomicRepoEntries.h"
#include "core/RepositoryFactory.h"
#include "properties/Configure.h"
#include "unit/ProvenanceTestHelper.h"
#include "unit/TestBase.h"
#include "unit/Catch.h"
#include "CustomProcessors.h"
#include "unit/TestControllerWithFlow.h"
#include "unit/EmptyFlow.h"
#include "unit/TestUtils.h"
#include "catch2/matchers/catch_matchers_string.hpp"

using namespace std::literals::chrono_literals;

const char* yamlConfig =
    R"(
Flow Controller:
    name: MiNiFi Flow
    id: 2438e3c8-015a-1000-79ca-83af40ec1990
Processors:
  - name: Generator
    id: 2438e3c8-015a-1000-79ca-83af40ec1991
    class: org.apache.nifi.processors.standard.TestFlowFileGenerator
    max concurrent tasks: 1
    scheduling strategy: TIMER_DRIVEN
    scheduling period: 100 ms
    penalization period: 300 ms
    yield period: 100 ms
    run duration nanos: 0
    auto-terminated relationships list:
    Properties:
      Batch Size: 3
  - name: TestProcessor
    id: 2438e3c8-015a-1000-79ca-83af40ec1992
    class: org.apache.nifi.processors.standard.TestProcessor
    max concurrent tasks: 1
    scheduling strategy: TIMER_DRIVEN
    scheduling period: 100 ms
    penalization period: 3 sec
    yield period: 1 sec
    run duration nanos: 0
    auto-terminated relationships list:
      - apple
      - banana
Connections:
  - name: Gen
    id: 2438e3c8-015a-1000-79ca-83af40ec1997
    source name: Generator
    source id: 2438e3c8-015a-1000-79ca-83af40ec1991
    source relationship name: success
    destination name: TestProcessor
    destination id: 2438e3c8-015a-1000-79ca-83af40ec1992
    max work queue size: 0
    max work queue data size: 1 MB
    flowfile expiration: 60 sec
Remote Processing Groups:

Controller Services:
  - name: defaultstatestorage
    id: 2438e3c8-015a-1000-79ca-83af40ec1995
    class: PersistentMapStateStorage
    Properties:
      Auto Persistence Interval:
          - value: 0 sec
      File:
          - value: flowcontrollertests_state.txt
)";

TEST_CASE("Flow shutdown drains connections", "[TestFlow1]") {
  TestControllerWithFlow testController(yamlConfig);
  auto controller = testController.controller_;
  auto root = testController.root_;

  testController.configuration_->set(minifi::Configure::nifi_flowcontroller_drain_timeout, "100 ms");

  TypedProcessorWrapper<minifi::processors::TestProcessor> sinkProc = root->findProcessorByName("TestProcessor");
  gsl_Assert(sinkProc);
  // prevent execution of the consumer processor
  sinkProc->yield(10s);

  std::map<std::string, minifi::Connection*> connectionMap;

  root->getConnections(connectionMap);
  // adds the single connection to the map both by name and id
  REQUIRE(connectionMap.size() == 2);

  testController.startFlow();

  // wait for the generator to create some files
  std::this_thread::sleep_for(std::chrono::milliseconds{1000});

  for (auto& it : connectionMap) {
    REQUIRE(it.second->getQueueSize() > 10);
  }

  controller->stop();

  REQUIRE(sinkProc.get().trigger_count == 0);

  for (auto& it : connectionMap) {
    REQUIRE(it.second->isEmpty());
  }
}

TEST_CASE("Flow shutdown waits for a while", "[TestFlow2]") {
  TestControllerWithFlow testController(yamlConfig);
  auto controller = testController.controller_;
  auto root = testController.root_;

  testController.configuration_->set(minifi::Configure::nifi_flowcontroller_drain_timeout, "10 s");

  TypedProcessorWrapper<minifi::processors::TestFlowFileGenerator> sourceProc = root->findProcessorByName("Generator");
  TypedProcessorWrapper<minifi::processors::TestProcessor> sinkProc = root->findProcessorByName("TestProcessor");

  std::promise<void> execSinkPromise;
  std::future<void> execSinkFuture = execSinkPromise.get_future();
  sinkProc.get().onTriggerCb_ = [&] {
    execSinkFuture.wait();
  };

  testController.startFlow();

  // wait for the source processor to enqueue its flowFiles
  auto flowFilesEnqueued = [&] { return root->getTotalFlowFileCount() >= 3; };
  REQUIRE(minifi::test::utils::verifyEventHappenedInPollTime(500ms, flowFilesEnqueued));

  REQUIRE(sourceProc.get().trigger_count.load() >= 1);

  execSinkPromise.set_value();
  controller->stop();

  REQUIRE(sourceProc.get().trigger_count.load() >= 1);
  REQUIRE(sinkProc.get().trigger_count.load() >= 3);
}

TEST_CASE("Flow stopped after grace period", "[TestFlow3]") {
  TestControllerWithFlow testController(yamlConfig);
  auto controller = testController.controller_;
  auto root = testController.root_;

  testController.configuration_->set(minifi::Configure::nifi_flowcontroller_drain_timeout, "1000 ms");

  TypedProcessorWrapper<minifi::processors::TestFlowFileGenerator> sourceProc = root->findProcessorByName("Generator");
  TypedProcessorWrapper<minifi::processors::TestProcessor> sinkProc = root->findProcessorByName("TestProcessor");

  std::promise<void> execSinkPromise;
  std::future<void> execSinkFuture = execSinkPromise.get_future();
  sinkProc.get().onTriggerCb_ = [&]{
    execSinkFuture.wait();
    static std::atomic<bool> first_onTrigger{true};
    bool isFirst = true;
    // sleep only on the first trigger
    if (first_onTrigger.compare_exchange_strong(isFirst, false)) {
      std::this_thread::sleep_for(std::chrono::milliseconds{1500});
    }
  };

  testController.startFlow();

  // wait for the source processor to enqueue its flowFiles
  auto flowFilesEnqueued = [&] { return root->getTotalFlowFileCount() >= 3; };
  REQUIRE(minifi::test::utils::verifyEventHappenedInPollTime(500ms, flowFilesEnqueued));

  REQUIRE(sourceProc.get().trigger_count.load() >= 1);

  execSinkPromise.set_value();
  controller->stop();

  REQUIRE(sourceProc.get().trigger_count.load() >= 1);
  REQUIRE(sinkProc.get().trigger_count.load() >= 1);
}

TEST_CASE("Extend the waiting period during shutdown", "[TestFlow4]") {
  TestControllerWithFlow testController(yamlConfig);
  auto controller = testController.controller_;
  auto root = testController.root_;

  std::chrono::milliseconds timeout_ms = 1000ms;

  testController.configuration_->set(minifi::Configure::nifi_flowcontroller_drain_timeout, fmt::format("{}", timeout_ms));

  TypedProcessorWrapper<minifi::processors::TestFlowFileGenerator> sourceProc = root->findProcessorByName("Generator");
  TypedProcessorWrapper<minifi::processors::TestProcessor> sinkProc = root->findProcessorByName("TestProcessor");

  std::promise<void> execSinkPromise;
  std::future<void> execSinkFuture = execSinkPromise.get_future();
  sinkProc.get().onTriggerCb_ = [&]{
    execSinkFuture.wait();
    static std::atomic<bool> first_onTrigger{true};
    bool isFirst = true;
    // sleep only on the first trigger
    if (first_onTrigger.compare_exchange_strong(isFirst, false)) {
      std::this_thread::sleep_for(std::chrono::milliseconds{1500});
    }
  };

  testController.startFlow();

  // wait for the source processor to enqueue its flowFiles
  auto flowFilesEnqueued = [&] { return root->getTotalFlowFileCount() >= 3; };
  REQUIRE(minifi::test::utils::verifyEventHappenedInPollTime(500ms, flowFilesEnqueued));

  REQUIRE(sourceProc.get().trigger_count.load() >= 1);

  std::thread shutdownThread([&]{
    execSinkPromise.set_value();
    controller->stop();
  });

  auto shutdownInitiated = std::chrono::steady_clock::now();
  auto shutdownDuration = [&] {return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - shutdownInitiated);};

  std::this_thread::sleep_for(std::chrono::milliseconds{500});
  while (shutdownDuration() < std::chrono::milliseconds(5000) && controller->isRunning()) {
    timeout_ms += 500ms;
    testController.getLogger()->log_info("Controller still running after {}, extending the waiting period to {}, ff count: {}",
        shutdownDuration(), timeout_ms, static_cast<unsigned int>(root->getTotalFlowFileCount()));
    testController.configuration_->set(minifi::Configure::nifi_flowcontroller_drain_timeout, fmt::format("{}", timeout_ms));
    std::this_thread::sleep_for(std::chrono::milliseconds{500});
  }

  REQUIRE(!controller->isRunning());
  REQUIRE(shutdownDuration().count() > 1500);

  shutdownThread.join();

  REQUIRE(sourceProc.get().trigger_count.load() >= 1);
  REQUIRE(sinkProc.get().trigger_count.load() >= 3);
}

TEST_CASE("FlowController::getFlowTopology exposes processors and connections", "[FlowTopology]") {
  TestControllerWithFlow testController(yamlConfig);
  auto topology = testController.controller_->getFlowTopology();

  REQUIRE(topology.root_group_name == "MiNiFi Flow");
  REQUIRE(topology.root_group_uuid.to_string().view() == std::string_view{"2438e3c8-015a-1000-79ca-83af40ec1990"});
  REQUIRE(topology.input_ports.empty());
  REQUIRE(topology.output_ports.empty());

  REQUIRE(topology.processors.size() == 2);
  const auto gen = std::ranges::find_if(topology.processors, [](const auto& p) { return p.name == "Generator"; });
  const auto tst = std::ranges::find_if(topology.processors, [](const auto& p) { return p.name == "TestProcessor"; });
  REQUIRE(gen != topology.processors.end());
  REQUIRE(tst != topology.processors.end());
  REQUIRE(gen->uuid.to_string().view() == std::string_view{"2438e3c8-015a-1000-79ca-83af40ec1991"});
  REQUIRE(gen->type == "TestFlowFileGenerator");

  REQUIRE(topology.connections.size() == 1);
  const auto& conn = topology.connections.front();
  REQUIRE(conn.name == "Gen");
  REQUIRE(conn.source_uuid == gen->uuid);
  REQUIRE(conn.destination_uuid == tst->uuid);
  REQUIRE(conn.relationships.size() == 1);
  REQUIRE(conn.relationships.front() == "success");
}

TEST_CASE("FlowController::getFlowTopology is stable across calls", "[FlowTopology]") {
  TestControllerWithFlow testController(yamlConfig);

  // Reporting tasks compare successive snapshots to decide whether the flow actually
  // changed, so two snapshots of an unchanged flow must be equal. getAllProcessors and
  // getConnections give no order guarantee; getFlowTopology sorts to compensate.
  const auto first = testController.controller_->getFlowTopology();
  const auto second = testController.controller_->getFlowTopology();
  REQUIRE(first == second);

  // ...and a genuine difference must be detected. Sanity-check that operator== is not
  // trivially true by perturbing each vector-valued member in turn.
  auto changed_processor = first;
  changed_processor.processors.at(0).name += "-renamed";
  REQUIRE(first != changed_processor);

  auto changed_connection = first;
  changed_connection.connections.at(0).relationships.emplace_back("failure");
  REQUIRE(first != changed_connection);

  auto removed_processor = first;
  removed_processor.processors.pop_back();
  REQUIRE(first != removed_processor);

  auto added_port = first;
  added_port.input_ports.push_back({.uuid = minifi::utils::IdGenerator::getIdGenerator()->generate(), .name = "in", .is_input = true});
  REQUIRE(first != added_port);
}

TEST_CASE("FlowController destructor releases resources", "[TestFlow5]") {
  TestControllerWithFlow controller(R"(
Flow Controller:
  name: Banana Bread
Processors:
- name: GenFF
  id: 00000000-0000-0000-0000-000000000001
  class: GenerateFlowFile
  scheduling strategy: TIMER_DRIVEN
  scheduling period: 10 sec
  auto-terminated relationships list:
    - success
Connections: []
Remote Processing Groups: []
Controller Services: []
)");

  controller.startFlow();

  REQUIRE(LogTestController::getInstance().countOccurrences("Creating scheduling agent") == 3);
  LogTestController::getInstance().clear();

  bool update_successful = controller.controller_->applyConfiguration("/flows/1", empty_flow).has_value();
  REQUIRE(update_successful);

  REQUIRE(LogTestController::getInstance().countOccurrences("Creating scheduling agent") == 3);
  REQUIRE(LogTestController::getInstance().countOccurrences("Destroying scheduling agent") == 3);
  LogTestController::getInstance().clear();

  // manually destroy the controller
  controller.controller_.reset();

  REQUIRE(minifi::test::utils::verifyLogLinePresenceInPollTime(0s, "Destroying FlowController"));
  REQUIRE(LogTestController::getInstance().countOccurrences("Destroying scheduling agent") == 3);
}

TEST_CASE("Flow update with unterminated relationships is rejected and the current flow is kept", "[TestFlow6]") {
  TestControllerWithFlow controller(R"(
Flow Controller:
  name: Banana Bread
Processors:
- name: GenFF
  id: 00000000-0000-0000-0000-000000000001
  class: GenerateFlowFile
  scheduling strategy: TIMER_DRIVEN
  scheduling period: 10 sec
  auto-terminated relationships list:
    - success
Connections: []
Remote Processing Groups: []
Controller Services: []
)");

  controller.startFlow();

  const auto result = controller.controller_->applyConfiguration("/flows/1", R"(
Flow Controller:
  name: Unterminated Flow
Processors:
- name: UnterminatedGenFF
  id: 00000000-0000-0000-0000-000000000002
  class: GenerateFlowFile
  scheduling strategy: TIMER_DRIVEN
  scheduling period: 10 sec
Connections: []
Remote Processing Groups: []
Controller Services: []
)");

  REQUIRE_FALSE(result.has_value());
  CHECK_THAT(result.error(), Catch::Matchers::ContainsSubstring("not terminated by any connection: [(\"UnterminatedGenFF\", \"success\")]"));
  CHECK(controller.controller_->getName() == "Banana Bread");
  CHECK(controller.root_->findProcessorByName("GenFF"));
  CHECK_FALSE(controller.root_->findProcessorByName("UnterminatedGenFF"));
}

TEST_CASE("Flow files are routed through process group ports", "[TestFlow7]") {
  // the connections from the ports have no relationship set, so they use the default relationship of the port
  TestControllerWithFlow controller(R"(
Flow Controller:
  name: Port Routing Flow
Processors:
- name: Generator
  id: 00000000-0000-0000-0000-000000000001
  class: org.apache.nifi.processors.standard.TestFlowFileGenerator
  scheduling strategy: TIMER_DRIVEN
  scheduling period: 100 ms
- name: Sink
  id: 00000000-0000-0000-0000-000000000002
  class: org.apache.nifi.processors.standard.TestProcessor
  scheduling strategy: TIMER_DRIVEN
  scheduling period: 100 ms
  auto-terminated relationships list:
    - apple
    - banana
Connections:
- name: GeneratorToChildInputPort
  id: 00000000-0000-0000-0000-000000000003
  source id: 00000000-0000-0000-0000-000000000001
  source relationship names:
    - success
  destination id: 00000000-0000-0000-0000-000000000011
- name: ChildOutputPortToSink
  id: 00000000-0000-0000-0000-000000000004
  source id: 00000000-0000-0000-0000-000000000012
  destination id: 00000000-0000-0000-0000-000000000002
Process Groups:
- name: Child
  id: 00000000-0000-0000-0000-000000000010
  Processors:
  - name: Middle
    id: 00000000-0000-0000-0000-000000000013
    class: org.apache.nifi.processors.standard.TestProcessor
    scheduling strategy: TIMER_DRIVEN
    scheduling period: 100 ms
    auto-terminated relationships list:
      - banana
  Input Ports:
  - id: 00000000-0000-0000-0000-000000000011
    name: in
  Output Ports:
  - id: 00000000-0000-0000-0000-000000000012
    name: out
  Connections:
  - name: ChildInputPortToMiddle
    id: 00000000-0000-0000-0000-000000000014
    source id: 00000000-0000-0000-0000-000000000011
    destination id: 00000000-0000-0000-0000-000000000013
  - name: MiddleToChildOutputPort
    id: 00000000-0000-0000-0000-000000000015
    source id: 00000000-0000-0000-0000-000000000013
    source relationship names:
      - apple
    destination id: 00000000-0000-0000-0000-000000000012
Remote Processing Groups: []
Controller Services: []
)");

  TypedProcessorWrapper<minifi::processors::TestProcessor> sink_proc = controller.root_->findProcessorByName("Sink");
  REQUIRE(sink_proc);
  // prevent the sink from consuming the flow files, so they stay in its incoming connection
  sink_proc->yield(10s);

  std::map<std::string, minifi::Connection*> connections;
  controller.root_->getConnections(connections);
  auto* const sink_connection = connections.at("ChildOutputPortToSink");

  controller.startFlow();

  CHECK(minifi::test::utils::verifyEventHappenedInPollTime(5s, [&] { return sink_connection->getQueueSize() > 0; }));
}
