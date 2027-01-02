FROM alpine:3.21 AS builder

RUN apk add --no-cache \
    build-base \
    cmake \
    libsodium-dev \
    libsodium-static \
    ninja \
    pkgconf

WORKDIR /src
COPY libs/proto/ /src/libs/proto/
COPY libs/net-ws/ /src/libs/net-ws/
COPY relay/ /src/relay/

RUN cmake -S /src/relay -B /build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DGHOSTTY_UNION_RELAY_STATIC=ON \
    && cmake --build /build --target ghostty-union-relay -j"$(nproc)" \
    && strip /build/ghostty-union-relay

FROM scratch

COPY --from=builder /build/ghostty-union-relay /ghostty-union-relay

USER 65532:65532
ENV PORT=8080
EXPOSE 8080

ENTRYPOINT ["/ghostty-union-relay"]
