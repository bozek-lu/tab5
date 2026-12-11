"""Send a firmware build to the Tab5 over Wi-Fi.

    python scripts/ota.py [host] [image]

host defaults to TAB5_HOST or tab5.local, image to firmware/build/tab5.bin.
The password (OTA_TOKEN) is read from firmware/main/secrets.h; it is never printed.
"""
import os
import re
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
host = sys.argv[1] if len(sys.argv) > 1 else os.environ.get("TAB5_HOST", "tab5.local")
image = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "firmware", "build", "tab5.bin")

with open(os.path.join(ROOT, "firmware", "main", "secrets.h"), encoding="utf-8") as f:
    m = re.search(r'#define\s+OTA_TOKEN\s+"([^"]+)"', f.read())
if not m:
    sys.exit("No OTA_TOKEN in firmware/main/secrets.h")

with open(image, "rb") as f:
    data = f.read()
print(f"Sending {os.path.basename(image)} ({len(data) // 1024} KB) to {host} ...")
req = urllib.request.Request(f"http://{host}/ota", data=data, method="POST",
                             headers={"X-Token": m.group(1), "Content-Type": "application/octet-stream"})
start = time.time()
with urllib.request.urlopen(req, timeout=180) as r:
    print(r.read().decode().strip(), f"({time.time() - start:.0f} s)")

# Wait for it to come back and report the running build
for _ in range(60):
    time.sleep(2)
    try:
        with urllib.request.urlopen(f"http://{host}/", timeout=3) as r:
            print(r.read().decode().strip())
            break
    except OSError:
        pass
else:
    sys.exit("The Tab5 did not come back within 2 minutes (it rolls back by itself if the build is broken).")
