#!/usr/bin/env python3
# Asserts that the bindings shipped in default_keybinds.json become Chimera's
# defaults when the user has not customized them.
#
# Usage: check-keybinds.py <effective bindings JSON> <default_keybinds.json> <controller>
import json
import sys

cfg = json.load(open(sys.argv[1]))
shipped = json.load(open(sys.argv[2]))
name = sys.argv[3]

want = shipped["AllTrollers"][name]
got = cfg.get("AllTrollers", {}).get(name)
if got is None:
    sys.exit(f"the frontend has no bindings at all for '{name}'")
differing = {k: (v, got.get(k)) for k, v in want.items() if got.get(k) != v}
if differing:
    sys.exit(f"bindings differ from the package's: {differing}")

want_analog = shipped.get("AllTrollersAnalog", {}).get(name)
n_analog = 0
if want_analog is not None:
    got_analog = cfg.get("AllTrollersAnalog", {}).get(name)
    if got_analog is None:
        sys.exit(f"the frontend has no analog bindings for '{name}'")
    for axis, bind in want_analog.items():
        gb = got_analog.get(axis)
        if gb is None:
            sys.exit(f"analog bind for '{axis}' was not adopted")
        for field, v in bind.items():
            if gb.get(field) != v and not (gb.get(field) in (None, "") and v in (None, "")):
                sys.exit(f"analog bind '{axis}.{field}' differs: shipped {v!r}, config {gb.get(field)!r}")
    n_analog = len(want_analog)

want_af = shipped.get("AllTrollersAutoFire", {}).get(name)
if want_af is not None:
    got_af = cfg.get("AllTrollersAutoFire", {}).get(name)
    if got_af != want_af:
        sys.exit(f"autofire bindings differ from the package's: shipped {want_af}, config {got_af}")

print(f"{name}: {len(want)} bindings and {n_analog} analog bindings adopted from the package")
