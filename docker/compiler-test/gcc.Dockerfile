# SPDX-License-Identifier: Apache-2.0
# SPDX-FileCopyrightText: See the NOTICE file distributed with this work for additional information regarding copyright ownership
# SPDX-FileContributor: Licensed to the Apache Software Foundation (ASF) under one or more contributor license agreements

ARG BASE_IMAGE

FROM ${BASE_IMAGE} AS build
LABEL maintainer="Apache NiFi <dev@nifi.apache.org>"

ENV MINIFI_BASE_DIR=/opt/minifi
ENV DEBIAN_FRONTEND=noninteractive

RUN mkdir -p $MINIFI_BASE_DIR
COPY . ${MINIFI_BASE_DIR}

# The gcc images contain a GCC built from source, whose fixincludes step saved copies of some system headers (e.g. pthread.h) into include-fixed/
# at the time the image was built. GCC uses these copies instead of the originals, so if a later glibc update changes these headers, the stale
# copies no longer match the rest of glibc, and compiling anything which includes <mutex>, <thread>, <filesystem> etc. fails.
# The bootstrap script installs packages which can pull in a glibc update, so update glibc now, and regenerate the fixed headers with mkheaders.
RUN apt update && apt install -y --only-upgrade libc6-dev && /usr/local/libexec/gcc/*/*/install-tools/mkheaders

RUN apt install -y sudo python3-venv

RUN cd $MINIFI_BASE_DIR/bootstrap && python3 -m venv venv && . venv/bin/activate \
                                       && pip install -r requirements.txt \
                                       && python main.py --noninteractive --skip-compiler-install --minifi-options="-DENABLE_ALL=ON -DMINIFI_RUST=ON -DMINIFI_FAIL_ON_WARNINGS=ON"
