import requests
import json
import os
import time
import argparse
from pathlib import Path


# Load configuration from .env in current directory
def load_env():
    env_file = Path(".env")
    config = {"JSCC_HOST": "localhost", "JSCC_PORT": "28000", "JSCC_SCHEME": "http"}
    if env_file.exists():
        print(f"Loading configuration file: {env_file}")
        with open(env_file) as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    key, value = line.split("=", 1)
                    config[key.strip()] = value.strip()
    return config


ENV_CONFIG = load_env()


def test_workflow(host, port, scheme):
    BASE_URL = f"{scheme}://{host}:{port}/api/v1"
    print(f"Targeting {BASE_URL}")

    # 1. Encode
    print("--- Testing Encode ---")
    image_path = "assets/kodim07.png"
    if not os.path.exists(image_path):
        print(f"Error: {image_path} not found.")
        return

    files = {"image": ("kodim07.png", open(image_path, "rb"), "image/png")}
    data = {"config": json.dumps({"image_id": "test_001", "width": 768, "height": 512})}

    try:
        start = time.time()
        response = requests.post(f"{BASE_URL}/encode", files=files, data=data)
        print(f"Encode took {time.time() - start:.2f}s")
    except requests.exceptions.ConnectionError:
        print(
            f"Connection refused to {BASE_URL}. Is the server running on port {port}?"
        )
        return

    if response.status_code != 200:
        print(f"Encode failed: {response.text}")
        return

    # Parse multipart response
    content_type = response.headers.get("content-type", "")
    if "boundary=" not in content_type:
        print("Error: Response is not multipart")
        print(response.headers)
        return

    boundary = content_type.split("boundary=")[1]
    # requests response.content is bytes
    # multipart boundaries are preceded by --

    parts = response.content.split(("--" + boundary).encode())

    symbols_part = None
    for part in parts:
        if b'name="symbols"' in part:
            header_end = part.find(b"\r\n\r\n")
            if header_end != -1:
                # Remove header and trailing \r\n
                # The part ends with \r\n before the next boundary, or -- at end
                # Standard split keeps the \r\n at the end of the chunk usually?
                # Let's align carefully.
                content = part[header_end + 4 :]
                # The split consumes the boundary. The content usually has a trailing \r\n
                # that belongs to the multipart delimiter structure, NOT the file.
                # But wait, python split behavior:
                # [ ... content \r\n ] --boundary
                # So the last 2 bytes are \r\n.
                symbols_part = content[:-2]
                break

    if symbols_part is None:
        print("Could not find symbols part")
        # Debug: print parts
        # print([p[:50] for p in parts])
        return

    print(f"Received symbols bytes: {len(symbols_part)}")

    # 2. Decode (Chunked)
    print("\n--- Testing Decode ---")

    # Split into chunks of 100kb
    chunk_size = 100 * 1024
    total_bytes = len(symbols_part)

    if not os.path.exists("tmp"):
        os.makedirs("tmp")

    for i in range(0, total_bytes, chunk_size):
        chunk = symbols_part[i : i + chunk_size]
        is_last = i + chunk_size >= total_bytes

        files = {"chunk": ("chunk.bin", chunk, "application/octet-stream")}
        config = {
            "image_id": "test_001",
            "width": 768,
            "height": 512,
            "fragment_id": i // chunk_size,
            "length": len(chunk) // 2,  # float16 count
        }

        print(f"Sending chunk {i} - {i + len(chunk)}")
        res = requests.post(
            f"{BASE_URL}/decode", files=files, data={"config": json.dumps(config)}
        )

        if res.status_code != 200:
            print(f"Decode failed at chunk {i}: {res.text}")
            break

        body_str = res.content.decode(errors="ignore")
        if "completed" in body_str:
            print("Decode COMPLETE!")
            # Extract image
            b_boundary = res.headers["content-type"].split("boundary=")[1]
            parts = res.content.split(("--" + b_boundary).encode())
            for part in parts:
                if b'name="image"' in part:
                    header_end = part.find(b"\r\n\r\n")
                    img_data = part[header_end + 4 : -2]
                    with open("tmp/restored_test.png", "wb") as f:
                        f.write(img_data)
                    print("Saved restored image to tmp/restored_test.png")

    # 3. Decode with Noise and Masking (Test)
    print("\n--- Testing Decode with SNR=10dB and Mask=0.5 ---")
    # We can reuse the same symbols.
    for i in range(0, total_bytes, chunk_size):
        chunk = symbols_part[i : i + chunk_size]

        files = {"chunk": ("chunk.bin", chunk, "application/octet-stream")}
        config = {
            "image_id": "test_002_noisy",
            "width": 768,
            "height": 512,
            "fragment_id": i // chunk_size,
            "length": len(chunk) // 2,
            "channel_info": {"snr": 7.0, "mask_ratio": 0.666},
        }

        # We only care about the last chunk for the image result
        res = requests.post(
            f"{BASE_URL}/decode", files=files, data={"config": json.dumps(config)}
        )

        if res.status_code != 200:
            print(f"Decode failed at chunk {i}: {res.text}")
            break

        body_str = res.content.decode(errors="ignore")
        if "completed" in body_str:
            print("Decode (Noisy/Masked) COMPLETE!")
            b_boundary = res.headers["content-type"].split("boundary=")[1]
            parts = res.content.split(("--" + b_boundary).encode())
            found_image = False
            for part in parts:
                if b'name="image"' in part:
                    header_end = part.find(b"\r\n\r\n")
                    img_data = part[header_end + 4 : -2]
                    with open("tmp/restored_noisy_masked.png", "wb") as f:
                        f.write(img_data)
                    print("Saved restored image to tmp/restored_noisy_masked.png")
                    found_image = True

            if not found_image:
                print("Warning: Completed but no image found?")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description="Deep JSCC API Test")
    parser.add_argument(
        "--host", default=ENV_CONFIG.get("JSCC_HOST", "localhost"), help="Server host"
    )
    parser.add_argument(
        "--port",
        type=int,
        default=int(ENV_CONFIG.get("JSCC_PORT", "28000")),
        help="Server port",
    )
    parser.add_argument(
        "--scheme",
        default=ENV_CONFIG.get("JSCC_SCHEME", "http"),
        choices=["http", "https"],
        help="Protocol scheme",
    )
    args = parser.parse_args()

    test_workflow(args.host, args.port, args.scheme)
