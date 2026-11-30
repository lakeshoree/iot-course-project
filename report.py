#!/usr/bin/env python3
"""Reliability summary from the Adafruit IO device log. Also saves device_log.csv."""
import csv, json
from datetime import datetime
from aio import GROUP, call

GAP_SECONDS = 100   # heartbeat is 30 s, so three missed in a row is a gap
LATE_SECONDS = 60

records, url = {}, f"/feeds/{GROUP}.log/data?limit=1000"
while url:
    page, headers = call("GET", url)
    for item in page:
        d = json.loads(item["value"])
        # "t" is the device's own sample time (0 if its clock was not set yet)
        d["time"] = d["t"] or datetime.fromisoformat(item["created_at"].replace("Z", "+00:00")).timestamp()
        records[(d["id"], d["s"])] = d          # drops duplicates from re-sends
    link = headers.get("Link", "")
    url = link.split(";")[0].strip("<> ") if 'rel="next"' in link else None

rows = sorted(records.values(), key=lambda d: (d["time"], d["b"], d["s"]))
if not rows:
    raise SystemExit("No data yet")

fmt = lambda t: datetime.fromtimestamp(t).strftime("%b %d %H:%M:%S")
boots = {}
for d in rows:
    boots.setdefault(d["id"], []).append(d["s"])
expected = sum(max(s) + 1 for s in boots.values())
print(f"{fmt(rows[0]['time'])} to {fmt(rows[-1]['time'])}")
print(f"Received {len(rows)} of {expected} records ({100 * len(rows) / expected:.2f}%), {len(boots)} boot(s)")
print(f"Alarms: {sum(d['e'] == 'alarm' for d in rows)}")
print(f"Records uploaded late (outage, then recovered): {sum(d['late'] > LATE_SECONDS for d in rows)}")
print("Gaps:")
for a, b in zip(rows, rows[1:]):
    if b["time"] - a["time"] > GAP_SECONDS:
        cause = (f"restart, reset reason {b['r']}" if a["id"] != b["id"]
                 else f"{b['s'] - a['s'] - 1} records lost")
        print(f"  {fmt(a['time'])}  {(b['time'] - a['time']) / 60:.1f} min  {cause}")

with open("device_log.csv", "w", newline="") as f:
    w = csv.DictWriter(f, ["time", "id", "b", "s", "t", "e", "r", "up", "mv", "door", "keys", "alarm", "late"],
                       extrasaction="ignore")
    w.writeheader()
    w.writerows(rows)
