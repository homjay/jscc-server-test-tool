#!/bin/bash
#
# Deep JSCC Server API test script
# Uses curl to exercise encode/decode endpoints
#

set -e

# Load configuration from .env in current directory (if present)
if [ -f ".env" ]; then
	echo "Loading configuration file: .env"
	set -a
	source ".env"
	set +a
fi

# Priority: CLI args > environment/.env > defaults
# Usage: ./test_api.sh [HOST] [PORT] [SCHEME]
# Example: ./test_api.sh 192.168.1.100 28000 http
#          or set in .env: JSCC_HOST=192.168.1.100
#                          JSCC_SCHEME=https
HOST="${1:-${JSCC_HOST:-localhost}}"
PORT="${2:-${JSCC_PORT:-28000}}"
SCHEME="${3:-${JSCC_SCHEME:-http}}"
BASE_URL="${SCHEME}://${HOST}:${PORT}/api/v1"
IMAGE_PATH="assets/kodim07.png"
TMP_DIR="tmp"

# Colored output helpers
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

echo_info() { echo -e "${GREEN}[INFO]${NC} $1"; }
echo_warn() { echo -e "${YELLOW}[WARN]${NC} $1"; }
echo_error() { echo -e "${RED}[ERROR]${NC} $1"; }

# Check prerequisites
check_dependencies() {
	for cmd in curl jq; do
		if ! command -v $cmd &>/dev/null; then
			echo_error "$cmd is not installed"
			exit 1
		fi
	done
}

# Extract a part from a multipart response
# Usage: extract_part <input_file> <part_name> <output_file>
extract_part() {
	local input_file="$1"
	local part_name="$2"
	local output_file="$3"
	local boundary="frame-boundary"

	# Use awk to handle binary data:
	# find part containing name="<part_name>" and copy payload between headers and next boundary
	awk -v name="$part_name" -v boundary="$boundary" -v outfile="$output_file" '
    BEGIN { RS="\r\n"; ORS=""; found=0; in_content=0 }
    {
        if (index($0, "--" boundary) > 0) {
            if (in_content) { exit }
            found=0; in_content=0
        }
        else if (index($0, "name=\"" name "\"") > 0) {
            found=1
        }
        else if (found && $0 == "") {
            in_content=1; found=0
        }
        else if (in_content) {
            print $0 "\r\n" >> outfile
        }
    }
    ' "$input_file"

	# Drop trailing CRLF
	if [ -f "$output_file" ]; then
		truncate -s -2 "$output_file" 2>/dev/null || true
	fi
}

# Health check
test_health() {
	echo_info "=== Health Check ==="
	response=$(curl -s "${SCHEME}://${HOST}:${PORT}/")
	echo "Response: $response"

	if echo "$response" | jq -e '.status == "running"' >/dev/null 2>&1; then
		echo_info "Server is running"
		return 0
	else
		echo_error "Server not running or response invalid"
		return 1
	fi
}

# Exercise encode endpoint
test_encode() {
	echo ""
	echo_info "=== Encode Test ==="

	if [ ! -f "$IMAGE_PATH" ]; then
		echo_error "Image not found: $IMAGE_PATH"
		return 1
	fi

	mkdir -p "$TMP_DIR"

	local config='{"image_id": "shell_test_001", "width": 768, "height": 512}'

	echo_info "Sending encode request..."
	local start_time=$(date +%s.%N)

	# Send request and save full response
	curl -s -X POST "${BASE_URL}/encode" \
		-F "image=@${IMAGE_PATH}" \
		-F "config=${config}" \
		-o "${TMP_DIR}/encode_response.bin" \
		-D "${TMP_DIR}/encode_headers.txt"

	local end_time=$(date +%s.%N)
	local duration=$(echo "$end_time - $start_time" | bc)

	echo_info "Encode duration: ${duration}s"

	# Validate response
	if [ ! -s "${TMP_DIR}/encode_response.bin" ]; then
		echo_error "Encode response is empty"
		return 1
	fi

	local response_size=$(stat -c%s "${TMP_DIR}/encode_response.bin")
	echo_info "Response size: ${response_size} bytes"

	# Extract symbols payload via helper Python snippet
	python3 <<'PYTHON_SCRIPT'
import sys

with open("tmp/encode_response.bin", "rb") as f:
    content = f.read()

# Locate symbols part
marker = b'name="symbols"'
idx = content.find(marker)
if idx == -1:
	print("Symbols part not found")
    sys.exit(1)

# Locate content start (skip headers)
header_end = content.find(b"\r\n\r\n", idx)
if header_end == -1:
	print("Failed to parse headers")
    sys.exit(1)

# Locate next boundary
data_start = header_end + 4
boundary_marker = b"--frame-boundary"
data_end = content.find(boundary_marker, data_start)
if data_end == -1:
    data_end = len(content)

# Trim trailing CRLF
symbols = content[data_start:data_end]
if symbols.endswith(b"\r\n"):
    symbols = symbols[:-2]

with open("tmp/symbols.bin", "wb") as f:
    f.write(symbols)

print(f"Extracted symbols bytes: {len(symbols)}")
PYTHON_SCRIPT

	if [ -f "${TMP_DIR}/symbols.bin" ]; then
		local symbols_size=$(stat -c%s "${TMP_DIR}/symbols.bin")
		echo_info "Symbols size: ${symbols_size} bytes"
		return 0
	else
		echo_error "Failed to extract symbols"
		return 1
	fi
}

# Exercise decode endpoint
test_decode() {
	echo ""
	echo_info "=== Decode Test ==="

	if [ ! -f "${TMP_DIR}/symbols.bin" ]; then
		echo_error "Symbols file missing; run encode test first"
		return 1
	fi

	local total_size=$(stat -c%s "${TMP_DIR}/symbols.bin")
	local chunk_size=$((100 * 1024)) # 100KB per chunk
	local offset=0
	local fragment_id=0

	echo_info "Total payload: ${total_size} bytes, chunk size: ${chunk_size} bytes"

	while [ $offset -lt $total_size ]; do
		# Extract current chunk
		local remaining=$((total_size - offset))
		local current_chunk_size=$chunk_size
		if [ $remaining -lt $chunk_size ]; then
			current_chunk_size=$remaining
		fi

		dd if="${TMP_DIR}/symbols.bin" of="${TMP_DIR}/chunk.bin" \
			bs=1 skip=$offset count=$current_chunk_size 2>/dev/null

		local length=$((current_chunk_size / 2)) # float16 count
		local config="{\"image_id\": \"shell_test_001\", \"width\": 768, \"height\": 512, \"fragment_id\": ${fragment_id}, \"length\": ${length}}"

		echo_info "Sending chunk ${fragment_id}: offset=${offset}, size=${current_chunk_size}"

		curl -s -X POST "${BASE_URL}/decode" \
			-F "chunk=@${TMP_DIR}/chunk.bin" \
			-F "config=${config}" \
			-o "${TMP_DIR}/decode_response.bin" \
			-D "${TMP_DIR}/decode_headers.txt"

		# Check if decode finished
		if grep -q "completed" "${TMP_DIR}/decode_response.bin" 2>/dev/null; then
			echo_info "Decode completed"

			# Extract image
			python3 <<'PYTHON_SCRIPT'
with open("tmp/decode_response.bin", "rb") as f:
    content = f.read()

marker = b'name="image"'
idx = content.find(marker)
if idx != -1:
    header_end = content.find(b"\r\n\r\n", idx)
    data_start = header_end + 4
    boundary_marker = b"--frame-boundary"
    data_end = content.find(boundary_marker, data_start)
    if data_end == -1:
        data_end = len(content)
    
    image_data = content[data_start:data_end]
    if image_data.endswith(b"\r\n"):
        image_data = image_data[:-2]
    
    with open("tmp/restored_shell.png", "wb") as f:
        f.write(image_data)
    print(f"Saved image: tmp/restored_shell.png ({len(image_data)} bytes)")
PYTHON_SCRIPT
			return 0
		fi

		offset=$((offset + current_chunk_size))
		fragment_id=$((fragment_id + 1))
	done

	echo_warn "Decode did not complete"
	return 1
}

# Decode with channel impairments
test_decode_noisy() {
	echo ""
	echo_info "=== Decode Test with SNR=10dB, mask_ratio=0.5 ==="

	if [ ! -f "${TMP_DIR}/symbols.bin" ]; then
		echo_error "Symbols file missing; run encode test first"
		return 1
	fi

	local total_size=$(stat -c%s "${TMP_DIR}/symbols.bin")
	local chunk_size=$((100 * 1024))
	local offset=0
	local fragment_id=0

	while [ $offset -lt $total_size ]; do
		local remaining=$((total_size - offset))
		local current_chunk_size=$chunk_size
		if [ $remaining -lt $chunk_size ]; then
			current_chunk_size=$remaining
		fi

		dd if="${TMP_DIR}/symbols.bin" of="${TMP_DIR}/chunk.bin" \
			bs=1 skip=$offset count=$current_chunk_size 2>/dev/null

		local length=$((current_chunk_size / 2))
		local config="{\"image_id\": \"shell_test_noisy\", \"width\": 768, \"height\": 512, \"fragment_id\": ${fragment_id}, \"length\": ${length}, \"channel_info\": {\"snr\": 10.0, \"mask_ratio\": 0.5}}"

		curl -s -X POST "${BASE_URL}/decode" \
			-F "chunk=@${TMP_DIR}/chunk.bin" \
			-F "config=${config}" \
			-o "${TMP_DIR}/decode_response.bin"

		if grep -q "completed" "${TMP_DIR}/decode_response.bin" 2>/dev/null; then
			echo_info "Decode with impairments completed"

			python3 <<'PYTHON_SCRIPT'
with open("tmp/decode_response.bin", "rb") as f:
    content = f.read()

marker = b'name="image"'
idx = content.find(marker)
if idx != -1:
    header_end = content.find(b"\r\n\r\n", idx)
    data_start = header_end + 4
    boundary_marker = b"--frame-boundary"
    data_end = content.find(boundary_marker, data_start)
    if data_end == -1:
        data_end = len(content)
    
    image_data = content[data_start:data_end]
    if image_data.endswith(b"\r\n"):
        image_data = image_data[:-2]
    
    with open("tmp/restored_noisy_shell.png", "wb") as f:
        f.write(image_data)
    print(f"Saved image: tmp/restored_noisy_shell.png ({len(image_data)} bytes)")
PYTHON_SCRIPT
			return 0
		fi

		offset=$((offset + current_chunk_size))
		fragment_id=$((fragment_id + 1))
	done

	echo_warn "Decode did not complete"
	return 1
}
# Main entrypoint
main() {
	echo "============================================"
	echo "   Deep JSCC Server API Test"
	echo "   Target: ${BASE_URL}"
	echo "============================================"
	echo ""

	check_dependencies

	if ! test_health; then
		echo_error "Server unavailable, aborting"
		exit 1
	fi

	test_encode
	test_decode
	test_decode_noisy

	echo ""
	echo_info "============================================"
	echo_info "   Test run complete"
	echo_info "   Outputs saved in ${TMP_DIR}/"
	echo_info "============================================"
}

main "$@"
