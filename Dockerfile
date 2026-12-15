# The image for building
# Base image: Ubuntu 24.04. Digest pin removed - the hand-typed
# sha256:7b1a6ab2... digest did not exist (registry 404).
# Pin to a real manifest digest once verified.
FROM ubuntu:24.04 AS build

# Fixed timestamp for reproducible builds
ARG SOURCE_DATE_EPOCH=1733011200
ENV SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH}

ENV LANG=en_US.UTF-8
ENV CCACHE_DIR=/ccache
ENV CCACHE_COMPRESS=true
ENV CCACHE_SLOPPINESS=include_file_ctime,include_file_mtime,time_macros

# Install dependencies
RUN \
    apt-get update && \
    apt-get upgrade -y -o Dpkg::Options::="--force-confold" && \
    apt-get update && \
    apt-get install -y \
      g++ \
      autoconf \
      cmake \
      git \
      ccache \
      libbz2-dev \
      libzstd-dev \
      liblzma-dev \
      libz-dev \
      libcurl4-openssl-dev \
      libssl-dev \
      libncurses-dev \
      libboost-thread-dev \
      libboost-iostreams-dev \
      libboost-date-time-dev \
      libboost-system-dev \
      libboost-filesystem-dev \
      libboost-program-options-dev \
      libboost-chrono-dev \
      libboost-test-dev \
      libboost-context-dev \
      libboost-regex-dev \
      libboost-coroutine-dev \
      libtool \
      doxygen \
      ca-certificates

ADD . /bitshares-core
WORKDIR /bitshares-core

RUN mkdir -p /ccache

# Compile
RUN --mount=type=cache,id=cpp-ccache,target=/ccache \
    ccache --show-stats && \
    ( git submodule sync --recursive || \
      find `pwd`  -type f -name .git | \
	while read f; do \
	  rel="$(echo "${f#$PWD/}" | sed 's=[^/]*/=../=g')"; \
	  sed -i "s=: .*/.git/=: $rel/=" "$f"; \
	done && \
      git submodule sync --recursive ) && \
    git submodule update --init --recursive && \
    cmake \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_COMPILER_LAUNCHER=ccache \
        -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
	-DGRAPHENE_DISABLE_UNITY_BUILD=ON \
        . && \
    make witness_node cli_wallet get_dev_key && \
    ccache --show-stats && \
    install -s programs/witness_node/witness_node \
               programs/genesis_util/get_dev_key \
               programs/cli_wallet/cli_wallet \
           /usr/local/bin && \
    #
    # Obtain version
    mkdir -p /etc/bitshares && \
    git rev-parse --short HEAD > /etc/bitshares/version

# The final image
# Base image: Ubuntu 24.04. Digest pin removed - the hand-typed
# sha256:7b1a6ab2... digest did not exist (registry 404).
FROM ubuntu:24.04
LABEL maintainer="The bitshares decentralized organisation"
ENV LANG=en_US.UTF-8
ENV SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH}

# Install required libraries
RUN \
    apt-get update && \
    apt-get upgrade -y -o Dpkg::Options::="--force-confold" && \
    apt-get update && \
    apt-get install --no-install-recommends -y \
      libcurl4 \
      ca-certificates \
    && \
    mkdir -p /etc/bitshares && \
    apt-get clean && \
    rm -rf /var/lib/apt/lists/* /tmp/* /var/tmp/*

COPY --from=build /usr/local/bin/* /usr/local/bin/
COPY --from=build /etc/bitshares/version /etc/bitshares/

WORKDIR /
RUN groupadd -g 10001 bitshares
RUN useradd -u 10000 -g bitshares -s /bin/bash -m -d /var/lib/bitshares --no-log-init bitshares
ENV HOME=/var/lib/bitshares
RUN chown bitshares:bitshares -R /var/lib/bitshares

# default exec/config files
ADD docker/default_config.ini /etc/bitshares/config.ini
ADD docker/default_logging.ini /etc/bitshares/logging.ini
ADD docker/bitsharesentry.sh /usr/local/bin/bitsharesentry.sh
RUN chmod a+x /usr/local/bin/bitsharesentry.sh

# Volume
VOLUME ["/var/lib/bitshares", "/etc/bitshares"]

# rpc service:
EXPOSE 8090
# p2p service:
EXPOSE 1776

# Make Docker send SIGINT instead of SIGTERM to the daemon
STOPSIGNAL SIGINT

# Temporarily commented out due to permission issues caused by older versions, to be restored in a future version
#USER bitshares:bitshares

# default execute entry
ENTRYPOINT ["/usr/local/bin/bitsharesentry.sh"]