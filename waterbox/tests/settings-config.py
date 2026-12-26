#!/usr/bin/env python3
# Writes a clean Chimera settings file for a headless test run, optionally
# pinning firmware paths under this core's name.
#
# Usage: settings-config.py <output settings JSON> <settings JSON> [<firmware JSON>]
import json
import sys

out = {}
if len(sys.argv) > 3 and sys.argv[3] and json.loads(sys.argv[3]):
    out["cores.chosenFirmware"] = json.dumps({"PCSX-Reloaded": json.loads(sys.argv[3])})
json.dump(out, open(sys.argv[1], "w"), indent=2)
