// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include <map>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "ReportLineageToAtlas.h"
#include "catch2/matchers/catch_matchers_string.hpp"
#include "core/Processor.h"
#include "core/logging/LoggerFactory.h"
#include "properties/Configure.h"
#include "unit/Catch.h"
#include "unit/ReportingTaskUtils.h"
#include "utils/PropertyErrors.h"

namespace org::apache::nifi::minifi::extensions::atlas::test {

namespace {

// Minimal in-memory ReportingTaskContext. Only the scheduling-path accessors carry
// state; the trigger-path ones (provenance repository, state manager, topology) are
// stubs, which is enough to exercise onSchedule.
class TestReportingTaskContext : public core::reporting::ReportingTaskContext {
 public:
  std::expected<std::string, std::error_code> getProperty(std::string_view name) const override {
    if (const auto it = properties_.find(std::string{name}); it != properties_.end()) {
      return it->second;
    }
    return std::unexpected(core::PropertyErrorCode::PropertyNotSet);
  }

  std::expected<std::string, std::error_code> getRawDynamicProperty(std::string_view name) const override {
    if (const auto it = dynamic_properties_.find(std::string{name}); it != dynamic_properties_.end()) {
      return it->second;
    }
    return std::unexpected(core::PropertyErrorCode::PropertyNotSet);
  }

  std::vector<std::string> getDynamicPropertyKeys() const override {
    std::vector<std::string> keys;
    for (const auto& [key, _] : dynamic_properties_) {
      keys.push_back(key);
    }
    return keys;
  }

  std::shared_ptr<core::controller::ControllerServiceHandle> getControllerService(const std::string&, const utils::Identifier&) const override { return nullptr; }
  std::shared_ptr<provenance::ProvenanceRepository> getProvenanceRepository() override { return nullptr; }
  core::StateManager* getStateManager() override { return nullptr; }
  uint8_t getMaxConcurrentTasks() const override { return 1; }
  core::reporting::FlowTopology getFlowTopology() const override { return {}; }
  void yield() override {}
  gsl::not_null<Configure*> getConfiguration() const override { return gsl::make_not_null(configuration_.get()); }

  void setProperty(std::string name, std::string value) { properties_.insert_or_assign(std::move(name), std::move(value)); }
  void setDynamicProperty(std::string name, std::string value) { dynamic_properties_.insert_or_assign(std::move(name), std::move(value)); }

 private:
  std::map<std::string, std::string> properties_;
  std::map<std::string, std::string> dynamic_properties_;
  std::shared_ptr<Configure> configuration_ = std::make_shared<ConfigureImpl>();
};

ReportLineageToAtlas makeTask() {
  const auto uuid = minifi::utils::IdGenerator::getIdGenerator()->generate();
  return ReportLineageToAtlas{core::reporting::ReportingTaskMetadata{
      .uuid = uuid,
      .name = "test-report-lineage-to-atlas",
      .logger = core::logging::LoggerFactory<ReportLineageToAtlas>::getLogger(uuid)}};
}

// The two properties onSchedule refuses to start without.
TestReportingTaskContext makeMinimalContext() {
  TestReportingTaskContext context;
  context.setProperty(std::string{ReportLineageToAtlas::AtlasUrls.name}, "http://atlas.example.com:21000");
  context.setProperty(std::string{ReportLineageToAtlas::DefaultNamespace.name}, "ns1");
  return context;
}

}  // namespace

TEST_CASE("ReportLineageToAtlas registers its properties", "[atlas]") {
  auto task = minifi::test::utils::make_reporting_task<ReportLineageToAtlas>("test-report-lineage-to-atlas");
  REQUIRE(task);
  REQUIRE(task->getName() == "test-report-lineage-to-atlas");
  task->initialize();

  // Sanity-check that each declared property is present in the supported set.
  const auto supported = task->getSupportedProperties();
  REQUIRE(supported.contains(ReportLineageToAtlas::AtlasUrls.name));
  REQUIRE(supported.contains(ReportLineageToAtlas::MiNiFiUrl.name));
  REQUIRE(supported.contains(ReportLineageToAtlas::DefaultNamespace.name));
  REQUIRE(supported.contains(ReportLineageToAtlas::FilesystemPathLevel.name));
  REQUIRE(supported.contains(ReportLineageToAtlas::ProvenanceBatchSize.name));
}

// initialize() is skipped deliberately: it only registers supported properties with a
// ReportingTaskDescriptor, and onSchedule reads properties straight from the context.
TEST_CASE("A malformed hostnamePattern names the offending property", "[atlas]") {
  auto task = makeTask();
  auto context = makeMinimalContext();
  context.setDynamicProperty("hostnamePattern.prod", "(unclosed");

  // Without handling, std::regex_error (a std::logic_error, not a minifi Exception)
  // escapes with only "Unexpected end of regex" and no hint which property is broken.
  REQUIRE_THROWS_WITH(task.onSchedule(context), Catch::Matchers::ContainsSubstring("hostnamePattern.prod"));
}

TEST_CASE("DIRECTORY path level collapses a file dataset to its directory", "[atlas]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("ns1");
  const Dataset dataset{.system = "file", .identifier = "/data/in/a.txt", .host = std::string{"localhost"},
      .attributes = {{"name", "/data/in/a.txt"}, {"path", "/data/in/a.txt"}}};

  const auto entry = ReportLineageToAtlas::datasetToEntity(dataset, ReportLineageToAtlas::FsPathLevel::DIRECTORY, resolver);

  REQUIRE(entry.qualified_name == "/data/in/@ns1");
  REQUIRE(entry.string_attributes.at("name") == "/data/in/");
  // The regression: `path` used to keep the full file path while name/qualifiedName were
  // collapsed, so the directory entity's `path` became whichever file was seen last.
  REQUIRE(entry.string_attributes.at("path") == "/data/in/");
}

TEST_CASE("Two files in one directory collapse to the same entity", "[atlas]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("ns1");
  const auto convert = [&resolver](std::string identifier) {
    const Dataset dataset{.system = "file", .identifier = identifier, .host = std::string{"localhost"},
        .attributes = {{"name", identifier}, {"path", identifier}}};
    return ReportLineageToAtlas::datasetToEntity(dataset, ReportLineageToAtlas::FsPathLevel::DIRECTORY, resolver);
  };

  const auto first = convert("/data/in/a.txt");
  const auto second = convert("/data/in/b.txt");

  // Atlas upserts by qualifiedName, so these are the same entity. Every attribute must
  // therefore agree, or whichever is published last silently wins.
  REQUIRE(first.qualified_name == second.qualified_name);
  REQUIRE(first.string_attributes.at("path") == second.string_attributes.at("path"));
  REQUIRE(first.string_attributes.at("name") == second.string_attributes.at("name"));
}

TEST_CASE("FILE path level keeps the full file path", "[atlas]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("ns1");
  const Dataset dataset{.system = "file", .identifier = "/data/in/a.txt", .host = std::string{"localhost"},
      .attributes = {{"name", "/data/in/a.txt"}, {"path", "/data/in/a.txt"}}};

  const auto entry = ReportLineageToAtlas::datasetToEntity(dataset, ReportLineageToAtlas::FsPathLevel::FILE, resolver);

  REQUIRE(entry.qualified_name == "/data/in/a.txt@ns1");
  REQUIRE(entry.string_attributes.at("path") == "/data/in/a.txt");
}

TEST_CASE("A non-file dataset is unaffected by the path level", "[atlas]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("ns1");
  const Dataset dataset{.system = "site-to-site-input-port", .identifier = "a/b", .host = std::string{"remote-nifi"}, .attributes = {}};

  const auto entry = ReportLineageToAtlas::datasetToEntity(dataset, ReportLineageToAtlas::FsPathLevel::DIRECTORY, resolver);

  REQUIRE(entry.type_name == "nifi_input_port");
  // not collapsed to "a", which DIRECTORY would do to a file path
  REQUIRE(entry.qualified_name == "a/b@ns1");
  // Asset.name is mandatory in Atlas, so it falls back to the identifier.
  REQUIRE(entry.string_attributes.at("name") == "a/b");
}

TEST_CASE("A well-formed hostnamePattern schedules cleanly", "[atlas]") {
  auto task = makeTask();
  auto context = makeMinimalContext();
  context.setDynamicProperty("hostnamePattern.prod", "prod-.*\\.example\\.com .*\\.internal");

  REQUIRE_NOTHROW(task.onSchedule(context));
}


TEST_CASE("A malformed Provenance Batch Size fails scheduling", "[atlas]") {
  auto task = makeTask();
  auto context = makeMinimalContext();
  context.setProperty(std::string{ReportLineageToAtlas::ProvenanceBatchSize.name}, "lots");
  REQUIRE_THROWS_WITH(task.onSchedule(context), Catch::Matchers::ContainsSubstring("Provenance Batch Size"));
}

TEST_CASE("A Provenance Batch Size of 0 (unlimited) schedules cleanly", "[atlas]") {
  auto task = makeTask();
  auto context = makeMinimalContext();
  context.setProperty(std::string{ReportLineageToAtlas::ProvenanceBatchSize.name}, "0");
  REQUIRE_NOTHROW(task.onSchedule(context));
}


namespace {
using Refs = std::unordered_set<AtlasEntity::Reference>;

AtlasEntity flowPath(Refs inputs, Refs outputs) {
  AtlasEntity entity{.type_name = "minifi_flow_path", .qualified_name = "p1@ns1", .string_attributes = {{"name", "GetFile, PutFile"}},
      .ref_attributes = {}, .ref_list_attributes = {}};
  if (!inputs.empty()) entity.ref_list_attributes.emplace("inputs", std::move(inputs));
  if (!outputs.empty()) entity.ref_list_attributes.emplace("outputs", std::move(outputs));
  return entity;
}
}  // namespace

TEST_CASE("A republished topology keeps the published datasets of a flow path", "[atlas][merge]") {
  // the topology knows only about its queues
  auto entity = flowPath({}, {{"minifi_queue", "qa@ns1"}, {"minifi_queue", "qb@ns1"}});
  const AtlasClient::RefLists published{
      {"inputs", {{"fs_path", "/in@ns1"}}},
      {"outputs", {{"fs_path", "/backup@ns1"}, {"minifi_queue", "qa@ns1"}}}};

  ReportLineageToAtlas::mergePublishedIntoTopology(entity, published);

  CHECK(entity.ref_list_attributes.at("inputs") == Refs{{"fs_path", "/in@ns1"}});
  CHECK(entity.ref_list_attributes.at("outputs") == Refs{{"fs_path", "/backup@ns1"}, {"minifi_queue", "qa@ns1"}, {"minifi_queue", "qb@ns1"}});
  CHECK(entity.string_attributes.at("name") == "GetFile, PutFile");
}

TEST_CASE("A republished topology drops the queues that are no longer in it", "[atlas][merge]") {
  auto entity = flowPath({}, {{"minifi_queue", "qa@ns1"}});
  const AtlasClient::RefLists published{
      {"inputs", {{"minifi_queue", "removed-in@ns1"}}},
      {"outputs", {{"minifi_queue", "qa@ns1"}, {"minifi_queue", "removed-out@ns1"}}}};

  ReportLineageToAtlas::mergePublishedIntoTopology(entity, published);

  CHECK(entity.ref_list_attributes.at("outputs") == Refs{{"minifi_queue", "qa@ns1"}});
  // sent as an empty list, otherwise Atlas would leave the removed queue in place
  REQUIRE(entity.ref_list_attributes.contains("inputs"));
  CHECK(entity.ref_list_attributes.at("inputs").empty());
}

TEST_CASE("A topology published for the first time is left as built", "[atlas][merge]") {
  auto entity = flowPath({}, {{"minifi_queue", "qa@ns1"}});
  ReportLineageToAtlas::mergePublishedIntoTopology(entity, {});
  CHECK_FALSE(entity.ref_list_attributes.contains("inputs"));
  CHECK(entity.ref_list_attributes.at("outputs") == Refs{{"minifi_queue", "qa@ns1"}});
}

TEST_CASE("A lineage update carries over everything already published", "[atlas][merge]") {
  auto entity = flowPath({}, {{"minifi_queue", "qa@ns1"}});
  const AtlasClient::RefLists published{
      {"inputs", {{"fs_path", "/in/first.txt@ns1"}}},
      {"outputs", {{"fs_path", "/out/first.txt@ns1"}, {"minifi_queue", "qa@ns1"}, {"minifi_queue", "other@ns1"}}}};

  ReportLineageToAtlas::mergePublishedIntoLineage(entity, published);

  CHECK(entity.ref_list_attributes.at("inputs") == Refs{{"fs_path", "/in/first.txt@ns1"}});
  CHECK(entity.ref_list_attributes.at("outputs") == Refs{{"fs_path", "/out/first.txt@ns1"}, {"minifi_queue", "qa@ns1"}, {"minifi_queue", "other@ns1"}});
}

}  // namespace org::apache::nifi::minifi::extensions::atlas::test
