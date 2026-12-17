// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include "NamespaceResolver.h"
#include "unit/Catch.h"

namespace org::apache::nifi::minifi::extensions::atlas::test {

TEST_CASE("NamespaceResolver returns default namespace when no rules match", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  REQUIRE(resolver.resolve("any-host.example.com") == "default-ns");
}

TEST_CASE("NamespaceResolver returns default for empty host", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  resolver.addRuleFromWhitespaceList("prod", ".*\\.prod\\.example\\.com");
  REQUIRE(resolver.resolve("") == "default-ns");
}

TEST_CASE("NamespaceResolver matches whitespace-separated regexes", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  resolver.addRuleFromWhitespaceList("prod", ".*\\.prod\\.example\\.com   192\\.168\\.[0-9]+\\.[0-9]+");
  resolver.addRuleFromWhitespaceList("staging", ".*\\.staging\\.example\\.com");

  REQUIRE(resolver.resolve("kafka.prod.example.com") == "prod");
  REQUIRE(resolver.resolve("192.168.1.42") == "prod");
  REQUIRE(resolver.resolve("kafka.staging.example.com") == "staging");
  REQUIRE(resolver.resolve("kafka.dev.example.com") == "default-ns");
}

TEST_CASE("NamespaceResolver picks first matching rule (insertion order)", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  resolver.addRuleFromWhitespaceList("east", ".*\\.example\\.com");
  resolver.addRuleFromWhitespaceList("west", "kafka\\.example\\.com");
  REQUIRE(resolver.resolve("kafka.example.com") == "east");
}

TEST_CASE("NamespaceResolver ignores empty patterns/names", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  resolver.addRuleFromWhitespaceList("prod", "");                       // no patterns -> rule dropped
  resolver.addRuleFromWhitespaceList("", ".*\\.prod\\.example\\.com");  // empty name -> rule dropped
  REQUIRE(resolver.resolve("host.prod.example.com") == "default-ns");
}


TEST_CASE("NamespaceResolver splits regexes on any whitespace, newlines included", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  // e.g. a YAML block scalar listing one pattern per line
  resolver.addRuleFromWhitespaceList("prod", ".*\\.prod\\.example\\.com\n192\\.168\\.[0-9]+\\.[0-9]+\r\n\tkafka-[0-9]+\n");

  CHECK(resolver.resolve("kafka.prod.example.com") == "prod");
  CHECK(resolver.resolve("192.168.1.42") == "prod");
  CHECK(resolver.resolve("kafka-3") == "prod");
  CHECK(resolver.resolve("kafka.dev.example.com") == "default-ns");
}

TEST_CASE("NamespaceResolver ignores a whitespace-only pattern list", "[atlas][namespace]") {
  NamespaceResolver resolver;
  resolver.setDefaultNamespace("default-ns");
  resolver.addRuleFromWhitespaceList("prod", " \n\t ");
  CHECK(resolver.resolve("anything") == "default-ns");
}

}  // namespace org::apache::nifi::minifi::extensions::atlas::test
