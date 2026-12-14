# SPDX-License-Identifier: Apache-2.0
# SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
# SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

from typing import Protocol, runtime_checkable

from minifi_behave.minifi.flow_definition import FlowDefinition


@runtime_checkable
class MinifiProtocol(Protocol):
    flow_definition: FlowDefinition

    def set_property(self, key: str, value: str): ...

    def set_log_property(self, key: str, value: str): ...

    def set_deploy_timeout_seconds(self, timeout_seconds: int): ...


def enable_openssl_fips_mode(minifi: MinifiProtocol):
    minifi.set_property("nifi.openssl.fips.support.enable", "true")


def enable_log_metrics_publisher(minifi: MinifiProtocol):
    minifi.set_property("nifi.metrics.publisher.LogMetricsPublisher.metrics", "RepositoryMetrics")
    minifi.set_property("nifi.metrics.publisher.LogMetricsPublisher.logging.interval", "1s")
    minifi.set_property("nifi.metrics.publisher.class", "LogMetricsPublisher")


def conf_c2_flow_url(minifi: MinifiProtocol, scenario_id: str):
    minifi.set_property(
        "nifi.c2.flow.url",
        f"http://minifi-c2-server-{scenario_id}:10090/c2/config?class=minifi-test-class",
    )


def set_up_ssl_properties(minifi: MinifiProtocol):
    minifi.set_property("nifi.remote.input.secure", "true")
    minifi.set_property("nifi.security.client.certificate", "/tmp/resources/minifi_client.crt")
    minifi.set_property("nifi.security.client.private.key", "/tmp/resources/minifi_client.key")
    minifi.set_property("nifi.security.client.ca.certificate", "/tmp/resources/root_ca.crt")
