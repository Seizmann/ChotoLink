# syntax=docker/dockerfile:1

# --- Build stage -------------------------------------------------------------
FROM debian:bookworm-slim AS build

RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential \
      ca-certificates \
      cmake \
      git \
      libssl-dev \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

RUN cmake -S . -B build \
      -DCMAKE_BUILD_TYPE=Release \
      -DCHOTOLINK_BUILD_TESTS=OFF \
    && cmake --build build --parallel \
    && cmake --install build --prefix /out

# --- Runtime stage -----------------------------------------------------------
FROM debian:bookworm-slim AS runtime

RUN apt-get update && apt-get install -y --no-install-recommends \
      ca-certificates \
      curl \
      libssl3 \
      libstdc++6 \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --no-create-home --shell /usr/sbin/nologin chotolink \
    && mkdir -p /data && chown chotolink:chotolink /data

COPY --from=build /out/bin/chotolink /usr/local/bin/chotolink

USER chotolink
ENV PORT=8080 \
    DB_PATH=/data/chotolink.db \
    BASE_URL=http://localhost:8080
VOLUME ["/data"]
EXPOSE 8080

HEALTHCHECK --interval=30s --timeout=3s --start-period=5s --retries=3 \
  CMD curl --fail --silent "http://127.0.0.1:${PORT}/healthz" || exit 1

ENTRYPOINT ["/usr/local/bin/chotolink"]
