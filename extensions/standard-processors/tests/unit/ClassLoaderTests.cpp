// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

#include <functional>
#include <memory>
#include <stdexcept>

#include "unit/TestBase.h"
#include "unit/Catch.h"
#include "core/ClassLoader.h"
#include "core/ObjectFactory.h"

TEST_CASE("TestLoader", "[TestLoader]") {
  TestController controller;
  REQUIRE(nullptr != core::ClassLoader::getDefaultClassLoader().instantiate("AppendHostInfo", "hosty"));
  REQUIRE(nullptr == core::ClassLoader::getDefaultClassLoader().instantiate("Don'tExist", "hosty3"));
  REQUIRE(nullptr == core::ClassLoader::getDefaultClassLoader().instantiate("", "EmptyEmpty"));
}

namespace {
struct TrackedComponent : core::CoreComponentImpl {
  using CoreComponentImpl::CoreComponentImpl;
  ~TrackedComponent() override { on_destroy(); }

  std::function<void()> on_destroy = [] {};
};
}  // namespace

TEST_CASE("instantiateRaw retains ownership until the filter accepts the component", "[TestLoader]") {
  TestController controller;
  auto& loader = core::ClassLoader::getDefaultClassLoader();
  loader.registerClass("TrackedComponent", std::make_unique<core::DefaultObjectFactory<TrackedComponent>>());
  const auto unregister = gsl::finally([&] { loader.unregisterClass("TrackedComponent"); });

  int destructions = 0;
  const auto track = [&](core::CoreComponent* component) {
    dynamic_cast<TrackedComponent&>(*component).on_destroy = [&] { ++destructions; };
  };

  SECTION("a throwing filter propagates its exception and destroys the component") {
    const auto throwing_filter = [&](core::CoreComponent* component) -> bool {
      track(component);
      throw std::runtime_error("filter failed");
    };
    REQUIRE_THROWS_AS(loader.instantiateRaw("TrackedComponent", "test", throwing_filter), std::runtime_error);
  }

  SECTION("a rejected component is destroyed") {
    REQUIRE(loader.instantiateRaw("TrackedComponent", "test", [&](core::CoreComponent* component) {
      track(component);
      return false;
    }) == nullptr);
  }

  SECTION("the caller owns an accepted component") {
    std::unique_ptr<core::CoreComponent> accepted{loader.instantiateRaw("TrackedComponent", "test", [&](core::CoreComponent* component) {
      track(component);
      return true;
    })};
    REQUIRE(accepted != nullptr);
    REQUIRE(destructions == 0);
  }

  REQUIRE(destructions == 1);
}
