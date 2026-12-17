FROM debian:11-slim@sha256:e5b6442dd2e9684cf5e87d8338b5968f3b348636fc0be6d7850a381e3731a2bd AS toolchain

ARG CONNECTOR_REPO=https://github.com/mariadb-corporation/mariadb-connector-c.git
ARG CONNECTOR_COMMIT=660ebb9518d6aad20d2aa09386909880a3d6ae06
ARG OPENSSL_URL=https://github.com/openssl/openssl/releases/download/openssl-3.5.10/openssl-3.5.10.tar.gz
ARG OPENSSL_SHA256=809c73022dfbda5dc7c6c6908cb838d59cbbace61c02f4e6b5cbf0b3c456ca03
ARG HLSDK_REPO=https://github.com/alliedmodders/hlsdk.git
ARG HLSDK_COMMIT=a0edb7792a96998d349325bebab8ea41ec5cb239
ARG METAMOD_REPO=https://github.com/alliedmodders/metamod-hl1.git
ARG METAMOD_COMMIT=18a10db686702e8ae9e0fcb5b5febf8881dc9c2d
ARG AMXX_RAW=https://raw.githubusercontent.com/alliedmodders/amxmodx
ARG AMXX_COMMIT=844eebd471635c197f5f4fffb71c2ea0628310fd
ARG AMXX_BASE=https://www.amxmodx.org/amxxdrop/1.10/amxmodx-1.10.0-git5488-base-linux.tar.gz
ARG AMXX_BASE_SHA256=b537f5c5972294afcd5b022e5ffc44627738dfb029ad1b2eab5dc482c8812391

RUN printf '%s\n' \
      'deb http://archive.debian.org/debian bullseye main' \
      'deb http://archive.debian.org/debian-security bullseye-security main' \
      > /etc/apt/sources.list \
 && rm -f /etc/apt/sources.list.d/* \
 && echo 'Acquire::Check-Valid-Until "false";' > /etc/apt/apt.conf.d/99archive \
 && printf '%s\n' \
      'Acquire::Retries "5";' \
      'Acquire::http::Timeout "30";' \
      'Acquire::https::Timeout "30";' \
      > /etc/apt/apt.conf.d/99retry

RUN dpkg --add-architecture i386 \
 && for i in 1 2 3 4 5; do apt-get update && break || sleep 10; done \
 && for i in 1 2 3 4 5; do \
      apt-get install -y --no-install-recommends \
        gcc-multilib g++-multilib build-essential \
        libc6-dev libc6-dev-i386 \
        cmake git curl ca-certificates \
        perl openssl mariadb-server \
      && break || sleep 10; \
    done \
 && rm -rf /var/lib/apt/lists/*

RUN mkdir -p /opt/amxmodx/public/sdk \
 && cd /opt/amxmodx/public \
 && printf '%s\n' \
      '95b36ac12a20d6ebfd048081a5cf2d58622bf4ea5a6d47f254bf09ba559a4c45  sdk/amxxmodule.h' \
      'f038616f046cca9398cf62c03bc93d2c456bb920b010ac1be9899efba3c674ac  sdk/amxxmodule.cpp' \
      '820a0591c36b5e1b41a7f9a8570523416f4c4909e5c45f7ba02f9e1833aad1e8  IGameConfigs.h' \
      'c5e13c8416448de1e16d851be3cb4cce7e8362c132529d922084e34fddf25d13  ITextParsers.h' \
      > SHA256SUMS \
 && for f in $(awk '{print $2}' SHA256SUMS); do \
      curl -fsSL --retry 5 -o "$f" "${AMXX_RAW}/${AMXX_COMMIT}/public/$f"; \
    done \
 && sha256sum -c --strict SHA256SUMS

RUN fetch() { mkdir -p "$1" && cd "$1" && git init -q && git fetch -q --depth 1 "$2" "$3" && git checkout -q FETCH_HEAD && test "$(git rev-parse HEAD)" = "$3"; } \
 && fetch /opt/hlsdk "${HLSDK_REPO}" "${HLSDK_COMMIT}" \
 && fetch /opt/metamod "${METAMOD_REPO}" "${METAMOD_COMMIT}"

RUN curl -fsSL --retry 5 -o /tmp/amxx-base.tgz "${AMXX_BASE}" \
 && echo "${AMXX_BASE_SHA256}  /tmp/amxx-base.tgz" | sha256sum -c --strict \
 && mkdir -p /opt/amxxpc /opt/original \
 && tar xzf /tmp/amxx-base.tgz -C /opt/amxxpc --strip-components=3 \
      addons/amxmodx/scripting/amxxpc addons/amxmodx/scripting/amxxpc32.so addons/amxmodx/scripting/include \
 && tar xzf /tmp/amxx-base.tgz -C /opt/original --strip-components=3 addons/amxmodx/modules/mysql_amxx_i386.so \
 && rm /tmp/amxx-base.tgz \
 && cd /opt/amxxpc && ./amxxpc | grep -q "AMX Mod X Compiler 1.10.0.5488"

RUN curl -fsSL --retry 5 -o /tmp/openssl.tgz "${OPENSSL_URL}" \
 && echo "${OPENSSL_SHA256}  /tmp/openssl.tgz" | sha256sum -c --strict \
 && mkdir /tmp/openssl && tar xzf /tmp/openssl.tgz -C /tmp/openssl --strip-components=1 \
 && cd /tmp/openssl \
 && export SOURCE_DATE_EPOCH=0 \
 && ./Configure linux-x86 -O2 -fPIC --prefix=/opt/openssl32 --libdir=lib --openssldir=/etc/ssl \
      no-shared no-module no-tests no-apps no-docs no-autoload-config no-engine no-dso \
 && make -j"$(nproc)" && make install_sw \
 && install -D -m 0644 LICENSE.txt /opt/openssl32/share/licenses/openssl/LICENSE \
 && rm -rf /tmp/openssl /tmp/openssl.tgz

RUN git init -q /tmp/connector \
 && cd /tmp/connector \
 && git remote add origin "${CONNECTOR_REPO}" \
 && git fetch -q --depth 1 origin "${CONNECTOR_COMMIT}" \
 && git checkout -q FETCH_HEAD \
 && test "$(git rev-parse HEAD)" = "${CONNECTOR_COMMIT}" \
 && sed -i 's/^\( *\)tmp_mysql\.net\.last_error);$/\1"%s", tmp_mysql.net.last_error);/' libmariadb/mariadb_lib.c \
 && sed -i 's/&hints, &res)) == EAI_AGAIN)$/\&hints, \&res)) == EAI_AGAIN \&\& 0)/' plugins/pvio/pvio_socket.c \
 && git diff --shortstat | grep -q "2 files changed, 2 insertions(+), 2 deletions(-)" \
 && cmake -S . -B build \
      -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS="-m32 -O2 -fPIC" \
      -DCMAKE_INSTALL_PREFIX=/opt/mariadb32 -DCMAKE_POSITION_INDEPENDENT_CODE=ON \
      -DINSTALL_LIBDIR=lib -DINSTALL_INCLUDEDIR=include \
      -DOPENSSL_ROOT_DIR=/opt/openssl32 -DOPENSSL_USE_STATIC_LIBS=ON \
      -DWITH_SSL=OPENSSL -DWITH_EXTERNAL_ZLIB=OFF -DWITH_CURL=OFF -DWITH_UNIT_TESTS=OFF \
      -DCLIENT_PLUGIN_CACHING_SHA2_PASSWORD=STATIC -DCLIENT_PLUGIN_SHA256_PASSWORD=STATIC \
      -DCLIENT_PLUGIN_CLIENT_ED25519=STATIC -DCLIENT_PLUGIN_PARSEC=STATIC \
      -DCLIENT_PLUGIN_MYSQL_CLEAR_PASSWORD=OFF -DCLIENT_PLUGIN_DIALOG=OFF \
      -DCLIENT_PLUGIN_AUTH_GSSAPI_CLIENT=OFF -DCLIENT_PLUGIN_ZSTD=OFF \
 && cmake --build build -j"$(nproc)" --target mariadbclient \
 && install -D -m 0644 build/libmariadb/libmariadbclient.a /opt/mariadb32/lib/libmariadbclient.a \
 && mkdir -p /opt/mariadb32/include \
 && cp -r include/. /opt/mariadb32/include/ && cp build/include/*.h /opt/mariadb32/include/ \
 && install -D -m 0644 COPYING.LIB /opt/mariadb32/share/licenses/mariadb-connector-c/COPYING.LIB \
 && rm -rf /tmp/connector

WORKDIR /src

FROM toolchain AS check
SHELL ["/bin/bash", "-o", "pipefail", "-c"]
ARG FUZZ_SEED=1
ARG FUZZ_ITERS=1000
ARG SOURCE_DATE_EPOCH
ARG COMMIT
ARG REPO=AMXX/mariadb-amxx
ENV SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH} COMMIT=${COMMIT} REPO=${REPO}
COPY CMakeLists.txt package.sh LICENSE /src/
COPY src /src/src
COPY test /src/test
RUN mkdir -p /out \
 && cmake -S /src -B /tmp/build \
      -DMARIADB_FUZZ_SEED="$FUZZ_SEED" -DMARIADB_FUZZ_ITERS="$FUZZ_ITERS" \
      -DMARIADB_PLUGIN_OUT=/tmp/build/mariadb_test.amxx -DMARIADB_BENCH_OUT=/tmp/build/mariadb_bench.amxx 2>&1 | tee /out/build.log \
 && cmake --build /tmp/build -j"$(nproc)" --target mariadb mariadb_harness mariadb_fuzz mariadb_load_check mariadb_so_check 2>&1 | tee -a /out/build.log \
 && cmake --build /tmp/build --target mariadb_check 2>&1 | sed -u -e "/^\[ *[0-9]*%\]/d" -e "/^Scanning dependencies/d" | tee /out/tests.log \
 && cp /tmp/build/mysql_amxx_i386.so /tmp/build/mariadb_test.amxx /tmp/build/mariadb_bench.amxx /out/ \
 && bash /src/package.sh /tmp/build /src /out

FROM scratch
COPY --from=check /out/ /
