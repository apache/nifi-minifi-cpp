<!--
  SPDX-License-Identifier: Apache-2.0
  SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
  SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements
-->

# Atlas behave tests

End-to-end tests of the `ReportLineageToAtlas` reporting task against a real Apache Atlas. They are tagged
`@MINIFI_EXTENSION_ATLAS`, so they run as part of `docker-verify-modular` when MiNiFi is built with
`-DMINIFI_EXTENSION_ATLAS=ON`.

## The Atlas image

The tests use [`adamdebreceni/atlas:2.5.0`](https://hub.docker.com/r/adamdebreceni/atlas), built from
[adamdebreceni/atlas-docker](https://github.com/adamdebreceni/atlas-docker). Apache does not publish an
Atlas image, so this one packages a complete single-node Atlas into one container:

- Apache Atlas 2.5.0, built from source
- the embedded HBase and Solr that Atlas manages itself, plus its Kafka notification broker
- Eclipse Temurin JDK 8 on Ubuntu 22.04, for `linux/amd64` and `linux/arm64`
- an entrypoint that starts HBase, Solr and Atlas one after the other, checking that each is ready
  before starting the next, and a data directory seeded at build time, so it takes about a minute to start
- REST API and web UI on port 21000, login `admin`/`admin`

Atlas needs a lot of memory: give Docker at least 6 GB.

The image is pinned to a version tag, so every run of a given commit tests against the same Atlas. To update
it, build and publish a new tag with the `build.sh` script of atlas-docker (see its README), e.g.

```
IMAGE_TAG=docker.io/adamdebreceni/atlas:<version> ./build.sh --push
```

then change `AtlasServerContainer.IMAGE` in `containers/atlas_server_container.py`. Do not point it at a
mutable tag such as `latest`.

## How the tests use it

Atlas is too heavy to start for every scenario, so all scenarios live in `atlas.feature` and share one
container:

- `environment.py` pulls the image and starts the container once in `before_all`, as `atlas-shared` on its
  own `atlas-shared-net` network, and waits up to 5 minutes for `/api/atlas/admin/status` to report `ACTIVE`.
  The MiNiFi (and NiFi) containers of every scenario join that network and reach Atlas at
  `http://atlas-shared:21000`; the steps reach it from the host through a Docker-assigned port.
- Each scenario uses its own metadata namespace (`${scenario_id}`), and all Atlas entities are deleted
  before each scenario, so scenarios do not see each other's lineage.

If the suite fails with "Shared Atlas server did not become available", check `docker logs atlas-shared`.
The entrypoint prints which stage did not come up and the tail of the Solr and Atlas logs.

## Namespaces across MiNiFi and NiFi

Atlas identifies an entity by its type and `qualifiedName`, which ends in `@<namespace>`. Lineage of a
Site-to-Site transfer only joins up with the receiving NiFi's if both sides describe the remote port in the
same namespace. With no rule configured, MiNiFi uses its `Default Metadata Namespace` for every host, which
is what the Site-to-Site scenario relies on. In a real deployment, map the receiving NiFi's host names to
its namespace with a dynamic property on the reporting task:

```
hostnamePattern.<namespace>: <regex> <regex> ...
```

The value is a list of regular expressions, matched against the whole host name and separated by
whitespace (newlines included). This is the same as the property of the same name on NiFi's
ReportLineageToAtlas.
