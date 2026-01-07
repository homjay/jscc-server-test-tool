# JSCC Server Test Tool

End-to-end tester for the Deep JSCC Server HTTP API. Three entry points are provided:

- C client: `test_api.c` (builds to `test_api`)
- Python client: `test_api.py`
- Shell client: `test_api.sh`

## Requirements

- C client: `libcurl`
- Python client: Python 3 and `requests`
- Shell client: `curl`, `jq`, plus `python3` for multipart extraction helper

## Configuration (HTTP/HTTPS)

Use `.env` to define the target server and protocol:

1. Copy the template file:

```bash
cp .env.example .env
```

2. Edit `.env`:

- `JSCC_HOST`: server host (default `localhost`)
- `JSCC_PORT`: server port (default `28000`)
- `JSCC_SCHEME`: protocol (`http` or `https`, default `http`)

> Tip: set `https` when the server is behind TLS.

## Usage

### 1) C client (no Python runtime required)

Build:

```bash
make
```

Run (CLI arguments take precedence over `.env`):

```bash
./test_api [host] [port] [scheme]

# Examples
./test_api localhost 28000 http
./test_api example.com 443 https
```

Artifacts are written to `tmp/` (e.g. `tmp/restored_c.png`).

### 2) Python client

Install dependency:

```bash
python3 -m pip install -U requests
```

Run:

```bash
python3 test_api.py --host localhost --port 28000 --scheme http
```

### 3) Shell client

Run:

```bash
./test_api.sh [HOST] [PORT] [SCHEME]

# Example
./test_api.sh localhost 28000 http
```

## Directory layout

- `assets/`: sample assets used for encode requests
- `tmp/`: generated outputs (created on demand)

## Troubleshooting

- Connection refused: ensure the server is running, ports are reachable, and `JSCC_SCHEME` matches the server protocol (HTTP vs HTTPS).
