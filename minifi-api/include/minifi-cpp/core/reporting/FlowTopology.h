// SPDX-License-Identifier: Apache-2.0
// SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
// SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
#pragma once

#include <string>
#include <vector>

#include "minifi-cpp/utils/Id.h"

namespace org::apache::nifi::minifi::core::reporting {

// Read-only snapshot of the current flow's structure, exposed to reporting tasks so
// they can describe the flow's topology to external systems (lineage/metadata catalogs,
// monitoring back-ends, etc.). Nested process groups are flattened, and process-group
// ports appear in `processors` like any other node (a Port is a pass-through at runtime,
// as a Funnel is). Endpoints on Connection are processor UUIDs.
// Equality lets a reporting task detect that the flow is unchanged and skip
// re-publishing it. The vectors are emitted in a deterministic order (sorted by
// uuid) so two snapshots of the same flow always compare equal.
struct FlowTopology {
  struct Processor {
    utils::Identifier uuid;
    std::string name;
    std::string type;   // short class name (e.g. "PutS3Object"), matches how the flow config references it

    bool operator==(const Processor&) const = default;
  };
  struct Connection {
    utils::Identifier uuid;
    std::string name;
    utils::Identifier source_uuid;
    utils::Identifier destination_uuid;
    std::vector<std::string> relationships;

    bool operator==(const Connection&) const = default;
  };

  utils::Identifier root_group_uuid;
  std::string root_group_name;
  std::vector<Processor> processors;
  std::vector<Connection> connections;

  bool operator==(const FlowTopology&) const = default;
};

}  // namespace org::apache::nifi::minifi::core::reporting
