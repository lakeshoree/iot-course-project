"""Small Adafruit IO REST helper shared by the scripts. Login comes from environment variables."""
import json, os, sys, urllib.request

GROUP = "uohmk"
USER, KEY = os.environ.get("AIO_USERNAME"), os.environ.get("AIO_KEY")
if not (USER and KEY):
    sys.exit('Set your Adafruit IO login first:\n  export AIO_USERNAME="your-username"\n  export AIO_KEY="your-key"')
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
