// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#pragma once

#include "minifi-cpp/core/reporting/FlowTopology.h"

namespace org::apache::nifi::minifi::core {

class FlowTopologyProvider {
 public:
  virtual ~FlowTopologyProvider() = default;
  virtual reporting::FlowTopology getFlowTopology() const = 0;
};

}  // namespace org::apache::nifi::minifi::core
