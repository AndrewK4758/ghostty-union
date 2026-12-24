# Ghostty Union Blind WebSocket Relay

Stateless, Qt-free C++20 WebSocket relay (`ghostty-union-relay`) that forwards opaque end-to-end encrypted binary frames between a paired desktop host and mobile client.

## Endpoints

- `GET /healthz` and `GET /health` — return `200 OK` with `{"status":"ok"}` (unauthenticated health probes; use `/health` on Google Cloud Run because GFE reserves `/healthz`).
- `GET /v1/relay?room=<hex32>&role=<host|client>` — RFC 6455 binary WebSocket upgrade.
  - Requires `Authorization: Bearer <hex64>` matching `RELAY_ADMISSION_KEY` (constant-time `sodium_memcmp`; invalid/missing/duplicate headers return `401` before query parsing or room lookup).
  - Requires `X-Room-Token: <hex64>`; the relay binds rooms to `SHA-256(X-Room-Token)` and rejects mismatches with `403`.
  - Authenticated reconnects for an occupied role replace the stale socket with close code `4001` (`role_replaced`) without disconnecting the peer.

## Limits & Runtime Behavior

- `MAX_ROOMS`: `256` fixed room slots (`503` when saturated).
- Pre-upgrade socket cap: `64` (`10s` HTTP header deadline, `8 KiB` max headers).
- Max binary WebSocket message: `1,048,640` bytes (`1 MiB + 64 B`; closes with `1009` above).
- Send-queue caps: `4 MiB` per connection, `64 MiB` global (closes slow readers with `4002`).
- Unmatched room idle reaper: `RELAY_IDLE_UNMATCHED_SECONDS` (default `300`, range `[1, 3600]`).
- Structured JSON logs emit to `stdout` without admission keys, room tokens, or query strings.

## Environment Variables

- `RELAY_ADMISSION_KEY` (required): exact 64 lowercase hex characters (`openssl rand -hex 32`).
- `PORT` (optional): listen port, default `8080`.
- `RELAY_IDLE_UNMATCHED_SECONDS` (optional): unmatched room idle timeout, default `300`.

## Build & Test

Standalone build (requires `libsodium`):

```bash
cmake -S relay -B relay-build -DCMAKE_BUILD_TYPE=Release
cmake --build relay-build -j"$(nproc)"
ctest --test-dir relay-build --output-on-failure
```

Root Ghostty Union CMake builds expose `-DGHOSTTY_UNION_BUILD_RELAY=AUTO|ON|OFF` (defaults to `AUTO` for unpackaged builds and `OFF` when `GHOSTTY_UNION_PACKAGED=ON`).

## Container & Cloud Run

```bash
docker build -f relay/Dockerfile -t ghostty-union-relay:v1 .
```

The runtime image runs as non-root UID/GID `65532:65532` and listens on `$PORT`. For Cloud Run:

```bash
gcloud run deploy ghostty-union-relay \
  --image="<registry>/ghostty-union-relay:v1" \
  --region="us-central1" \
  --cpu=1 --memory=256Mi \
  --min-instances=0 --max-instances=1 \
  --concurrency=100 --timeout=3600 \
  --allow-unauthenticated \
  --env-vars-file="<private-0600-env-file>"
```

Store client/host relay configuration outside version control with mode `0600` (for example `~/.config/ghostty-union/relay.env`). On GCP Cloud Run, prefer Secret Manager (`--set-secrets=RELAY_ADMISSION_KEY=...:latest`) over `--env-vars-file` if you want to keep the admission key out of GCP Admin/System Audit logs.
