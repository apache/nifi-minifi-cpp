<!--
  SPDX-License-Identifier: Apache-2.0
  SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
  SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
-->

## Table of Contents

- [ReportLineageToAtlas](#ReportLineageToAtlas)
- [SiteToSiteProvenanceReportingTask](#SiteToSiteProvenanceReportingTask)


## ReportLineageToAtlas

### Description

Report flow data set level lineage to Apache Atlas.

### Properties

In the list below, the names of required properties appear in bold. Any other properties (not in bold) are considered optional. The table also indicates any default values, and whether a property supports the NiFi Expression Language.

| Name                           | Default Value | Allowable Values   | Description                                                                                                                 |
|--------------------------------|---------------|--------------------|-----------------------------------------------------------------------------------------------------------------------------|
| **Atlas URLs**                 |               |                    | Comma-separated list of Atlas REST endpoints, e.g. http://atlas:21000                                                       |
| Atlas Username                 |               |                    | Username for Atlas HTTP Basic authentication.                                                                               |
| Atlas Password                 |               |                    | Password for Atlas HTTP Basic authentication.<br/>**Sensitive Property: true**                                              |
| SSL Context Service            |               |                    | Controller service used for HTTPS Atlas endpoints.                                                                          |
| **MiNiFi URL for Atlas**       |               |                    | How this MiNiFi agent identifies itself to Atlas (used as minifi_flow.url).                                                 |
| **Default Metadata Namespace** |               |                    | Atlas metadata namespace used when no hostnamePattern.* rule matches. This is the '@cluster' suffix in every qualifiedName. |
| **Filesystem Path Level**      | DIRECTORY     | FILE<br/>DIRECTORY | Whether to emit one fs_path entity per file, or per containing directory.                                                   |
| **Provenance Batch Size**      | 1000          |                    | Maximum number of provenance events to consume per trigger. 0 means unlimited.                                              |


## SiteToSiteProvenanceReportingTask

### Description

Publishes Provenance events using the Site To Site protocol. The events are read from the agent's provenance repository and are sent in JSON format to the remote input port of a NiFi instance.

### Properties

In the list below, the names of required properties appear in bold. Any other properties (not in bold) are considered optional. The table also indicates any default values, and whether a property supports the NiFi Expression Language.

| Name                | Default Value | Allowable Values | Description                                                                                                                               |
|---------------------|---------------|------------------|-------------------------------------------------------------------------------------------------------------------------------------------|
| **Destination URL** |               |                  | The URL of the destination NiFi instance in the format of http(s)://host:port/nifi. This is used to initiate the Site-to-Site connection. |
| **Batch Size**      | 100           |                  | The maximum number of provenance events to send to the destination in a single transaction.                                               |
| SSL Context Service |               |                  | The SSL Context Service used to provide client certificate information for TLS/SSL (https) connections.                                   |
| Port UUID           |               |                  | Specifies remote NiFi Port UUID.                                                                                                          |
| **Idle Timeout**    | 15 s          |                  | Max idle time for remote service                                                                                                          |
