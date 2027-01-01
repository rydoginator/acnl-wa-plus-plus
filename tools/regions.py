"""Resolve verified regional symbols for one executable revision."""

import base64
import json
import struct
import zlib
from pathlib import Path

from .ips import BASE, require as check

PROFILES = Path(__file__).resolve().parents[1] / "profiles"
FOLD_RX = {
    'd98ee7eaa2b71089f912a2201830d60f52a1f520389a17d4a50e12c0f4a3a7f7':
    '17dda21aebdd54b543dcaf7a33da531c0d036ec26e23dedf903d53908c68da3b',
    'ca4e7b1f27ab0923eb216d184d59ef58662ef5b49e5c7347fe875e47b04d5991':
    'e1aba1a021636cbebcf5e47eba26c69742dc7bf9371c44e3e3cabc92640b03f0',
}
ADLER_SIZE = 0x3B0


def branch_target(address, instruction):
    check(instruction >> 24 == 0xEB, f"Expected ARM BL at {address:#x}")
    displacement = ((instruction & 0xFFFFFF) ^ 0x800000) - 0x800000
    return address + 8 + displacement * 4


def spans(profile):
    """Yield the original fill byte and extent of each writable packing span."""
    offset = profile["layout"]["data"] - BASE
    metadata = zlib.decompress(base64.b64decode(profile["runs"]))
    for step, length, fill in struct.iter_unpack("<HBB", metadata):
        offset += step
        yield offset, fill, length


def title_id(profile):
    # The update gives us the code. Luma and Azahar still want the base game's title ID.
    return "00040000" + profile["title"][8:]


def bindings(profile, reference):
    sites = profile["sites"]
    layout = profile["layout"]
    title = title_id(profile)
    hooks = {hook["site"]: hook for hook in profile["hooks"]}
    values = {
        "textSize": layout["text"],
        "roBase": layout["ro"],
        "dataBase": layout["data"],
        "stockEnd": (layout["limit"] + 4095) & ~4095,
        "factoryCRC": profile["factoryCRC"],
        "musicBL": profile["musicBL"],
        "furnitureInitialize": profile["townInit"]["original"],
        "structureInitState": profile["townInit"]["structureState"],
        "titleLow": int(title[8:], 16),
        "sendAction": profile["sendAction"],
        "actionTableFlags": profile["actionTableFlags"],
        "commitAction": branch_target(profile["actionCommit"], 0xeb00a5c2),
        "gardenReload": hooks["gardenReload"]["addr"],
        "gardenOp": hooks["gardenReload"]["op"],
        "itemBalloon": hooks["itemBalloon"]["addr"],
        "actionHash": reference["actionHash"],
    }
    for name in ("capacities", "imports", "menuRoot", "fsSession", "fsFlags", "fsMount",
                 "stringTable", "reloadFn", "gardenSave"):
        values[name] = sites[name]
    for name, module in reference["modules"].items():
        values[name + "CRC"] = module["crc"]
        if name == "ModuleFtr":
            values.update(module["sites"])
    values.update(profile["callbacks"])

    # Each AcFtr command contains an independently matched call to the same setter.
    for name, site, span in (("visitTurn", "turnStateCall", 0x64),
                             ("visitPush", "slideState4", 0xA8),
                             ("visitPull", "slideState5", 0xAC)):
        hook = hooks[site]
        check(hook["original"] == hooks["turnStateCall"]["original"] and hook["addr"] % 4 == 0,
              f"Unmatched AcFtr state call {site}")
        values[name] = hook["addr"] - span
    lines = [f"#define OF_pocketLockSp {profile['pocketLockSp']}"]
    lines.extend(f"#define OF_{name} {value:#x}u" for name, value in values.items())
    lines.extend([f"#define OF_title 0x{title}ull", f'#define OF_titlePath "{title}"'])
    return "\n".join(lines) + "\n"


def load(name):
    reference = json.loads((PROFILES / "reference.json").read_text())
    profile = json.loads((PROFILES / f"{name}.json").read_text())
    check(profile["name"] == name and not profile["issues"], "Unresolved profile")
    sites = profile["sites"]
    check(set(sites) == set(reference["requiredSites"]) and all(sites.values()),
          "Missing regional site")
    check(set(profile["callbacks"]) >= set(reference["requiredCallbacks"]),
          "Incomplete indoor bindings")
    check(profile["pocketLockSp"] in (12, 328), "Unsupported pocket layout")
    recipe = reference["recipe"]
    check(profile["primary"] == recipe["primary"], "Invalid primary hook count")
    for hook, expected in zip(profile["hooks"], recipe["hooks"], strict=True):
        site = hook["site"]
        check(site == expected["site"] and hook["gateway"] == expected["gateway"],
              f"Gateway mismatch at {site}")
        if expected["op"] >> 24 == 0xEB:
            check(branch_target(hook["addr"], hook["op"]) == hook["original"],
                  f"Invalid call at {site}")
        else:
            check(hook["op"] == expected["op"], f"Invalid opcode at {site}")
        if site in sites:
            check(sites[site] == hook["addr"], f"Address mismatch at {site}")
    return profile, reference
