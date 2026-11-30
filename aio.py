"""Small Adafruit IO REST helper shared by the scripts. Reads secrets.h."""
import json, re, urllib.request
from pathlib import Path

GROUP = "uohmk"
_secrets = dict(re.findall(r'^\s*#define\s+(\w+)\s+"([^"]*)"',
                           (Path(__file__).parent / "secrets.h").read_text(), re.M))
USER, KEY = _secrets["AIO_USERNAME"], _secrets["AIO_KEY"]
BASE = f"https://io.adafruit.com/api/v2/{USER}"


def call(method, path, body=None):
    """Returns (parsed JSON, headers). Raises urllib.error.HTTPError on failure."""
    url = path if path.startswith("https://") else BASE + path
    req = urllib.request.Request(
        url, method=method, data=None if body is None else json.dumps(body).encode(),
        headers={"X-AIO-Key": KEY, "Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=30) as r:
        text = r.read()
        return (json.loads(text) if text.strip() else None), r.headers
