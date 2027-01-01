// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include <string>

#include "ExtractorDispatcher.h"
#include "extractors/FilePathExtractor.h"
#include "provenance/Provenance.h"
#include "unit/Catch.h"
#include "utils/Id.h"

namespace org::apache::nifi::minifi::extensions::atlas::test {

// Test-only subclass exposing setters for the fields the ProvenanceEventRecord
// interface doesn't otherwise let us write to directly (attributes, in particular).
class TestProvenanceEvent : public provenance::ProvenanceEventRecordImpl {
 public:
  TestProvenanceEvent(ProvenanceEventType type, std::string component_type)
      : ProvenanceEventRecordImpl(type, utils::IdGenerator::getIdGenerator()->generate(), std::move(component_type)) {}

  void addAttribute(std::string key, std::string value) {
    attributes_.insert_or_assign(std::move(key), std::move(value));
  }
};

namespace {

std::unique_ptr<TestProvenanceEvent> make(provenance::ProvenanceEventRecord::ProvenanceEventType type, std::string component_type, std::string transit_uri) {
  auto e = std::make_unique<TestProvenanceEvent>(type, std::move(component_type));
  e->setTransitUri(transit_uri);
  return e;
}

}  // namespace

TEST_CASE("FilePath extractor: file:///path → fs_path", "[atlas][extractor][file]") {
  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::FETCH, "FetchFile", "file:///data/input/foo.csv");

  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.inputs.size() == 1);
  REQUIRE(refs.inputs[0].system == "file");
  REQUIRE(refs.inputs[0].identifier == "/data/input/foo.csv");
  REQUIRE(refs.inputs[0].host == "localhost");
}

TEST_CASE("FilePath extractor: PutFile SEND → output", "[atlas][extractor][file]") {
  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::SEND, "PutFile", "file:///data/output/result.parquet");

  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.outputs.size() == 1);
  REQUIRE(refs.outputs[0].identifier == "/data/output/result.parquet");
}

TEST_CASE("SiteToSitePort extractor: RemoteProcessGroupPort with URL", "[atlas][extractor][s2s]") {
  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::SEND, "RemoteProcessGroupPort", "https://remote-nifi.example.com/nifi-api/data-transfer/output-ports/some-port-id/transactions");
  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.outputs.size() == 1);
  REQUIRE(refs.outputs[0].system == "site-to-site-input-port");
  REQUIRE(refs.outputs[0].host == "remote-nifi.example.com");
}

TEST_CASE("Unrecognized event returns empty refs", "[atlas][extractor]") {
  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::ATTRIBUTES_MODIFIED, "UpdateAttribute", "");
  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.empty());
}


TEST_CASE("FilePath extractor decodes the percent-encoding of pathToUri", "[atlas][extractor][file]") {
  // what pathToUri makes of "/data/my file.txt"
  const std::string transit_uri = "file:///data/my%20file.txt";

  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::SEND, "PutFile", transit_uri);

  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.outputs.size() == 1);
  CHECK(refs.outputs[0].identifier == "/data/my file.txt");
  CHECK(refs.outputs[0].attributes.at("path") == "/data/my file.txt");
  CHECK(refs.outputs[0].host == "localhost");
}

TEST_CASE("FilePath extractor keeps the host of a UNC path", "[atlas][extractor][file]") {
  // what pathToUri makes of the Windows path "\\server\share\x.txt"
  const std::string transit_uri = "file://server/share/x.txt";

  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::SEND, "PutFile", transit_uri);

  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.outputs.size() == 1);
  CHECK(refs.outputs[0].identifier == "/share/x.txt");
  CHECK(refs.outputs[0].host == "server");
}

TEST_CASE("FilePath extractor splits file URIs into host and path", "[atlas][extractor][file]") {
  using extractors::FilePathExtractor;
  const auto check = [](std::string_view uri, std::string_view host, std::string_view path) {
    const auto parsed = FilePathExtractor::parseFileUri(uri);
    REQUIRE(parsed);
    CHECK(parsed->host == host);
    CHECK(parsed->path == path);
  };
  check("file:/data/a.txt", "localhost", "/data/a.txt");
  check("file:///data/a.txt", "localhost", "/data/a.txt");
  check("file://localhost/data/a.txt", "localhost", "/data/a.txt");
  // a POSIX path that itself starts with "//" keeps both slashes
  check("file:////data/a.txt", "localhost", "//data/a.txt");
  check("file:///C:/data/a.txt", "localhost", "/C:/data/a.txt");
  check("file:///data/%C3%A9t%C3%A9.txt", "localhost", "/data/\xC3\xA9t\xC3\xA9.txt");
  // decoded once only
  check("file:///data/100%2525.txt", "localhost", "/data/100%25.txt");
  // a '%' that does not start an escape is kept as is
  check("file:///data/100%.txt", "localhost", "/data/100%.txt");
  check("file:///data/a%2.txt", "localhost", "/data/a%2.txt");
  check("file:///data/a.txt?query#fragment", "localhost", "/data/a.txt");
  check("file:///data/a%3Fb%23c.txt", "localhost", "/data/a?b#c.txt");

  CHECK_FALSE(FilePathExtractor::parseFileUri("file://server"));
  CHECK_FALSE(FilePathExtractor::parseFileUri("file:"));
  CHECK_FALSE(FilePathExtractor::parseFileUri("http://host/data/a.txt"));
}


TEST_CASE("SiteToSitePort extractor keys the port on its id and names it after the remote instance's name", "[atlas][extractor][s2s]") {
  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::SEND, "RemoteProcessGroupPort", "http://remote-nifi:8080/nifi-api/data-transfer/input-ports/p1/transactions/t1/flow-files");
  event->addAttribute("s2s.port.id", "471deef6-2a6e-4a7d-912a-81cc17e3a204");
  event->addAttribute("s2s.port.name", "from-minifi");

  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.outputs.size() == 1);
  CHECK(refs.outputs[0].identifier == "471deef6-2a6e-4a7d-912a-81cc17e3a204");
  CHECK(refs.outputs[0].attributes.at("name") == "from-minifi");
}

TEST_CASE("SiteToSitePort extractor leaves the name to the reporting task when the remote name is unknown", "[atlas][extractor][s2s]") {
  ExtractorDispatcher dispatcher;
  auto event = make(provenance::ProvenanceEventRecord::RECEIVE, "RemoteProcessGroupPort", "http://remote-nifi:8080/nifi-api/data-transfer/output-ports/p1/transactions/t1/flow-files");
  event->addAttribute("s2s.port.id", "9cf15a63-0166-1000-1b29-027406d96013");

  const auto refs = dispatcher.dispatch(*event);
  REQUIRE(refs.inputs.size() == 1);
  CHECK_FALSE(refs.inputs[0].attributes.contains("name"));
}

}  // namespace org::apache::nifi::minifi::extensions::atlas::test
