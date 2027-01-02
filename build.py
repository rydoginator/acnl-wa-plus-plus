#!/usr/bin/env python3
"""Build an ACNL:WA++ IPS from a matched executable profile."""

import argparse
import hashlib
import re
import struct
import sys
import tempfile
from pathlib import Path
from zipfile import ZIP_DEFLATED, ZipFile

from tools import packed, regions
from tools.ips import BASE, PBASE, PEND, branch, decode_branch, pack, require, run, symbols

ROOT = Path(__file__).resolve().parent
GAME = ROOT / "ips/gameplay"
VERSION = (ROOT / "VERSION").read_text().strip()
FLOWERS = "Fg/Bcres/Flowers.bin"
CHAIR = "Sound/FroggyChair.bcwar"
LEGACY_CHAIR_SHA256 = "fcfb8b2639fb78e515544ee43da6438943e20aa68dbeb4f9529f41a47ed4620a"
PROFILES = sorted(path.stem for path in regions.PROFILES.glob("*-*.json"))
# Only this executable has been matched to the ModuleOutdoor tree initializer.
TREE_SHA = "48b53900f83bf5cb0290707311662ba00652a204700aadcee390cee1927cea7e"
SOURCES = (
    GAME / "payload.cpp", GAME / "runtime.cpp", GAME / "syscalls.S", GAME / "font.S",
    ROOT / "src/outdoor.cpp", *sorted((ROOT / "src/outdoor").glob("*.cpp")),
    ROOT / "src/native.cpp", ROOT / "src/native_fs.cpp",
    ROOT / "src/native_placements.cpp", ROOT / "src/pocket.s", ROOT / "ips/pocket_inline.S",
    ROOT / "ips/expanded/runtime.S", GAME / "settings.cpp", GAME / "settings.S",
)
NATIVE_CALLS = (
    "construct", "vsync", "input", "view", "plain", "header", "trigButton",
    "touchPane", "scrollStep", "heapAlloc", "fgModel", "oldRow", "splitInit", "splitLoad", "splitDtor", "gfxRead",
    "makeChildHeap", "fontHeapSlot", "fontManager", "nativeTopDraw",
)
SETTINGS_HOOKS = {
    "menuTitle": "settingsTitle", "menuRow": "settingsRow", "menuTick": "settingsTick",
    "fwInit": "init", "frameStep": "frame", "drawStep": "draw", "inputStep": "system_step",
    "layoutEntry": "layout", "showEntry": "show", "viewCall": "note", "bareCall": "bone",
    "palette1": "paletteMatrix", "palette2": "rigidMatrix", "fgHeap": "fieldHeap",
    "flowerCall": "flowerLookup", "flowerMaterial": "selectMaterial",
    "topPass": "topPass", "bottomPass": "bottomPass", "endPass": "endPass",
    "displaySlots": "displaySlots", "paneDraw": "drawPane", "layoutDone": "finishLayout",
    "graphicsHeapCall": "createGraphicsHeap",
}


def prepare_profile(work, profile, reference):
    sites = profile["sites"]
    # UlcdFramework::procDraw_ and swapBuffer_ have the same instruction
    # layout in the matched images. Follow the two verified BLs from
    # Layout::DrawSave through Drawer::Draw to Pane::MakeUniformDataSelf (slot 26).
    swap = sites["inputStep"]
    draw_call = sites["layoutEntry"] - 0xb20
    layout = profile["layoutDraw"]
    drawer = regions.branch_target(draw_call, layout["drawerCall"])
    pane = regions.branch_target(drawer + 0x3c, layout["paneCall"])
    require(pane + 0x34 == layout["uniformSite"], "Unrecognized NW pane dispatch")
    sites.update(topPass=swap + 0x238, bottomPass=swap + 0x2a0, endPass=swap + 0x2d4,
                 displaySlots=swap + 0xa4, paneDraw=pane + 0x34, layoutDone=draw_call + 0x40)
    # Matched UI heap constructor and Old 3DS root-size selection in each image.
    memory = profile["visitMemory"]
    ui = memory["uiCall"]
    require(ui == sites["vramA"] - 0xe8 and
            sites["gameHeaps"] - memory["rootSelect"] in (0x60, 0x1cc),
            "Unrecognized heap initialization")
    sites["uiHeapInit"] = ui
    # Follow the framework's graphics initializer to its graphicHeap creation.
    graphics_init = regions.branch_target(sites["fwSize"] - 0x64, memory["graphicsInitOp"])
    graphics_call = graphics_init + 0x30
    require(regions.branch_target(graphics_call, memory["graphicsHeapOp"]) == sites["makeChildHeap"]
            and memory["fontHeapSlot"] == sites["fwPointer"] + 0x2c0,
            "Unrecognized graphics or font heap initialization")
    sites.update(graphicsHeapCall=graphics_call, fontHeapSlot=memory["fontHeapSlot"])
    # SystemTask draws each eye with CMP r0,#0 / BLNE / NOP / NOP.
    # The first NOP is Vapecord's hook. Redirect only the preceding call.
    hud = profile["topHud"]
    left = hud["leftCall"]
    right = left + 0xe4
    draw = decode_branch(left, hud["leftOp"])
    require(hud["leftOp"] >> 24 == hud["rightOp"] >> 24 == 0x1b and
            draw == decode_branch(right, hud["rightOp"]) and
            BASE <= left < right < draw < profile["layout"]["ro"] and
            hud["fontManager"] == sites["fwPointer"] - 12,
            "Unrecognized SystemTask draw or font manager")
    sites.update(topLeftCall=left, topRightCall=right, nativeTopDraw=draw,
                 fontManager=hud["fontManager"])
    sites.update(actionCommit=profile["actionCommit"], gripPermission=sites["blockedRoom"] - 0x350)
    names = [*reference["recipe"]["sites"], "uiHeapInit", "actionCommit", "gripPermission"]
    hook = dict(site="uiHeapInit", addr=ui, op=memory["uiOp"], gateway=packed.FIRST_GATE,
                original=regions.branch_target(ui, memory["uiOp"]))
    for entry in profile["hooks"]:
        for key in ("gateway", "original"):
            require(not packed.FIRST_GATE <= entry[key] < packed.FIRST_GATE + 20,
                    "Visit gateway space already used")
    # The commit call follows AcPlayer's action initializer. Its native
    # target serializes the 38-byte player action, including pose and sequence.
    commit = sites["actionCommit"]
    require(sites["startGrip"] - commit == 0xa728, "Unmatched AcPlayer setter")
    additions = [hook,
        dict(site="actionCommit", addr=commit, op=0xeb00a5c2, gateway=packed.FIRST_GATE + 4,
             original=regions.branch_target(commit, 0xeb00a5c2)),
        dict(site="gripPermission", addr=sites["gripPermission"], op=0xe92d4010,
             gateway=packed.FIRST_GATE + 8, original=packed.FIRST_GATE + 12)]
    profile["hooks"][profile["primary"]:profile["primary"]] = additions
    profile["primary"] += len(additions)
    (work / "region.inc").write_text(regions.bindings(profile, reference))
    addresses = ", ".join(hex(sites[name]) for name in names)
    (work / "static_profile.inc").write_text(
        "enum Site { " + ", ".join(names) + ", siteCount };\n"
        'inline constexpr u32 staticSites[] __attribute__((section(".data.sites"))) = {'
        + addresses + '};\n#include "sounds.inc"\n'
    )
    primary = profile["primary"]
    hooks = profile["hooks"]
    records, gates = packed.move_gates(hooks[:primary], work / "trampoline_table.hpp")
    for hook in hooks[primary:]:
        require(hook["op"] >> 24 == 0xEB, "Expected a shared ARM call")
        address = hook["addr"]
        records.append((address - BASE, branch(address, hook["gateway"], True)))
    # HeapInit has separate Old/New paths. On Old transfer 0x98000
    # from device to normal, accounting for it in all three size consumers.
    # The matched root selector stores r1 at sp+8 on both paths.
    linear = sites["linearInitCall"]
    records.extend([
        (linear + 0x24 - BASE, pack(0xe2410926)),  # sub r0,r1,#0x98000
        (linear + 0x38 - BASE, pack(0xe2400812)),  # sub r0,r0,#0x120000 after 0x3000000
        (memory["rootSelect"] - BASE, pack(0x02411926)),  # subeq r1,r1,#0x98000
    ])
    # The second song-menu multiplayer probe selects room packet 86.
    # All matched revisions call the same predicate as roomStateSend here.
    room = next(hook for hook in hooks if hook["site"] == "roomStateSend")
    song_probe = sites["menuWriteStage"] + 0x2c
    require(song_probe == sites["menuStereoItems"] - 0x84 and room["original"] == sites["multiPlayer"],
            "Unrecognized stereo menu branch")
    records.append((song_probe - BASE, branch(song_probe, room["gateway"], True)))
    return records, gates


# Keep the linker and the IPS writer on the same address or every menu hook lands a word off.
def settings_start(sites):
    # Japanese Census readers start on a four-byte boundary. Leave their
    # first word untouched when the new section needs eight-byte alignment.
    return (sites["censusBegin"] + 7) & ~7


def link_payload(tools, work, profile):
    sites = profile["sites"]
    hook_count = len({hook["gateway"] for hook in profile["hooks"]})
    flags = [
        "--target=arm-none-eabi", "-march=armv6k", "-marm", "-mfpu=vfpv2", "-mfloat-abi=hard",
        "-Oz", "-ffreestanding", "-fno-builtin", "-fno-exceptions", "-fno-rtti",
        "-fno-unwind-tables", "-fno-asynchronous-unwind-tables", "-fno-strict-aliasing",
        "-fno-use-cxa-atexit", "-ffunction-sections", "-fdata-sections",
        "-I" + str(work), "-I" + str(ROOT / "include"), "-I" + str(GAME),
        "-include", str(work / "region.inc"), f"-DOF_HOOK_COUNT={hook_count}",
        f'-DACNLWA_VERSION=u"{VERSION}"',
        f'-DOF_FLOWER_SD_PATH="/luma/titles/{regions.title_id(profile)}/romfs/Fg/Bcres/Flowers.bin"',
        f"-DOF_fwPointer={sites['fwPointer']:#x}", f"-DOF_scenePointer={sites['scenePointer']:#x}",
    ]
    objects = []
    sources = SOURCES
    trace = tools.trace_tree or tools.trace_town
    usa = profile["sha"] == TREE_SHA
    require(usa or not trace, "Town diagnostics require USA original update 1830")
    if usa:
        flags.append("-DOF_USA_FONT_REPORT")
    if trace:
        require(sites["heapAlloc"] == 0x317b74 and sites["splitAlloc"] == 0x56b7bc,
                "Unexpected tree loader ABI")
        sources += (GAME / "tree.S",)
        flags.append("-DOF_TREE_HEAP")
        if tools.trace_tree:
            flags.append("-DOF_TRACE_TREE")
    for source in sources:
        target = work / (source.stem + ".o" if source.suffix == ".cpp" else source.name + ".o")
        options = ["-std=c++17", "-Wall", "-Wextra"] if source.suffix == ".cpp" else []
        # Preserve cross-file inlining in the fixed RX window. Keep the
        # linker-script-selected native and settings objects outside LTO.
        if source.parent.name == "outdoor" or source.name == "outdoor.cpp":
            target = work / ("outdoor_" + source.stem + ".o")
            options.append("-flto")
        if source.stem in ("native_placements", "native_fs", "native"):
            options.append("-mthumb")
        # Plain assembly already uses linker symbols and needs no C preprocessor.
        compile_flags = flags[:3] if source.suffix == ".s" else flags
        run(tools.clang, *compile_flags, *options, "-c", source, "-o", target)
        objects.append(target)

    definitions = {name: sites[name] for name in NATIVE_CALLS}
    definitions.update(
        layout_continue=sites["layoutEntry"] + 4, show_continue=sites["showEntry"] + 4,
        empty_uniform=sites["paneDraw"] + 0x64,
        top_continue=sites["topPass"] + 4, bottom_continue=sites["bottomPass"] + 4,
        draw_exit=sites["endPass"] + 4, display_continue=sites["displaySlots"] + 4,
        native_visit_resume=sites["visitResume"], native_pocket_resume=sites["pocketResume"],
        census_begin=settings_start(sites), census_end=sites["censusEnd"], payload_data=packed.DATA,
    )
    if usa:
        definitions.update(native_set_font=0x4d9368)
    if trace:
        definitions.update(tree_resume=sites["heapAlloc"] + 0x60,
                           submit_resume=0x56b2b4, prepare_resume=0x56b7b8)
        if tools.trace_tree:
            definitions.update(complete_resume=0x56b6a4)
    elf = work / "payload.elf"
    run(tools.lld, "-flavor", "gnu", "-m", "armelf", "-T", GAME / "payload.ld",
        "--no-undefined", "--gc-sections", "--icf=safe", "-u", "fontHeapReturn",
        "-u", "initializeTownFurniture",
        *(f"--defsym={name}={value:#x}" for name, value in definitions.items()),
        *(["-u", "treeCreated", "-u", "treeSubmit"] if trace else []),
        *objects, "-o", elf)
    addresses = symbols(tools.objdump, elf)
    require(addresses["payload_entry"] == PBASE and addresses["payload_status"] == packed.DATA,
            "Incorrect payload layout")
    require(addresses["__payload_bss_end"] <= PEND, "BSS exceeds reserved space")
    return elf, addresses


def emit_patch(tools, work, profile, reference, assets):
    records, gates = prepare_profile(work, profile, reference)
    elf, addresses = link_payload(tools, work, profile)
    sites = profile["sites"]

    def section(name):
        output = work / (name[1:] + ".bin")
        run(tools.objcopy, "-O", "binary", "--only-section=" + name, elf, output)
        return output.read_bytes()

    # Matched POP {r4,pc} following the two regional MOVs in GetFontHeapSize.
    # Leave the MOVs and the literal at +4 available to the 3GX loader.
    site = profile["fontHeapReturn"]
    require(site % 4 == 0 and BASE < site < profile["layout"]["ro"], "Invalid font return")
    records.append((site - BASE, branch(site, addresses["fontHeapReturn"])))
    for site in (sites["topLeftCall"], sites["topRightCall"]):
        records.append((site - BASE, branch(site, addresses["drawBeforeHud"], True)))
    # Only the BsFtrMgr vtable's Initialize slot. Other UtlBase<Base>
    # subclasses, including the structure manager, keep their native dispatch.
    init = profile["townInit"]
    layout = profile["layout"]
    target = addresses["initializeTownFurniture"]
    require(layout["ro"] <= init["slot"] < layout["data"] and
            BASE <= init["original"] < layout["ro"] and
            layout["data"] <= init["structureState"] < layout["limit"] and
            PBASE <= target < packed.FIRST_GATE and
            not (target | init["slot"] | init["original"] | init["structureState"]) & 3,
            "Invalid BsFtrMgr initialization binding")
    records.append((init["slot"] - BASE, pack(target)))
    if profile["sha"] == TREE_SHA:
        # Preserve FontData::Load's original LR, including on a failed read.
        records.append((0x52eeb8 - BASE, branch(0x52eeb8, addresses["reportFontLoad"], True)))
    if tools.trace_tree or tools.trace_town:
        # Branch without link. The native stack and LR stay intact for each veneer.
        probes = [(sites["heapAlloc"] + 0x5c, "treeCreated"), (0x56b2b0, "treeSubmit"),
                  (0x56b7b4, "treePrepare")]
        if tools.trace_tree:
            probes.append((0x56b6a0, "treeComplete"))
        for site, symbol in probes:
            records.append((site - BASE, branch(site, addresses[symbol])))

    flower_code = section(".flowers")
    records.append((sites["oldRow"] - BASE, flower_code))
    for site, symbol in (("splitAlloc", "flowerRequestAlloc"), ("seasonRead", "flowerRead")):
        target = addresses[symbol]
        require(sites["oldRow"] <= target < sites["oldRow"] + len(flower_code), "Flower hook ABI")
        records.append((sites[site] - BASE, branch(sites[site], target, True)))
    settings = section(".settings")
    start, end = settings_start(sites), sites["censusEnd"]
    require(0 < len(settings) <= end - start, "Settings overflow")
    require(settings.count(b"OF3DPK00") == 1, "Missing flower option marker")
    for text in ("ACNL:WA++", VERSION, "Top 60 FPS (beta)", "Bottom 60 FPS (beta)", "3D flowers (beta)"):
        require(text.encode("utf-16-le") in settings, f"Missing menu string {text}")
    if FLOWERS in assets:
        settings = settings.replace(b"OF3DPK00", b"OF3DPK01")
    records.append((start - BASE, settings))
    # Enable the Census tab, show five rows and keep independent pose histories.
    for name, instruction in {"tabGate": 0xE3A00040, "menuCount": 0xE3A00005,
                              "fwSize": 0xE3A00902}.items():
        records.append((sites[name] - BASE, pack(instruction)))
    records.append((sites["menuSkip"] - BASE, branch(sites["menuSkip"], sites["menuAfter"])))
    # displaySlots preserves the selected bottom slot in r6 through both eye binds.
    records.append((sites["inputStep"] + 0xd4 - BASE, pack(0xe596013c)))  # ldr r0,[r6,#316]
    for site, symbol in SETTINGS_HOOKS.items():
        target = addresses[symbol]
        require(start <= target < end and target % 4 == 0, f"Invalid ARM target {symbol}")
        link = site not in ("layoutEntry", "showEntry", "topPass", "bottomPass", "endPass", "displaySlots")
        records.append((sites[site] - BASE, branch(sites[site], target, link)))

    descriptor = section(".of_debug_api")
    title = regions.title_id(profile)
    require(struct.unpack("<14I", descriptor) == (0x3144464F, 1, 56, int(title[8:], 16)) + (0,) * 10,
            "Invalid diagnostic descriptor")
    # Publish only addresses of existing state. The optional 3GX observes
    # these variables without adding a trace loop or file access to gameplay.
    fields = ("displays", "held", "pendingTap", "guestScene", "animationReady",
              "visitHeap", "indoorLoad", "outgoingPower", "received", "powerNotices")
    pointers = []
    for field in fields:
        symbol = f"_ZN9furniture{len(field)}{field}E"
        pointer = addresses.get(symbol, addresses.get(symbol + ".0", 0))
        require(packed.DATA <= pointer < addresses["__payload_bss_end"], "Missing " + field)
        pointers.append(pointer)
    descriptor = struct.pack("<14I", 0x3144464F, 2, 56, int(title[8:], 16), *pointers)
    sections = {PBASE: section(".text"), addresses["of_debug_api"]: descriptor,
                packed.DATA: section(".data")}
    require(packed.DATA + len(sections[packed.DATA]) <= addresses["__payload_bss_start"]
            <= addresses["__payload_bss_end"], "Data overlaps BSS")
    patch, _, chair_offset = packed.make_patch(
        tools, work, profile, sections, profile["hooks"], records, gates, addresses)
    if CHAIR in assets:
        patch = enable_chair(patch, chair_offset)
    return patch


def enable_chair(patch, address):
    position = 5
    while position < len(patch) - 3:
        start = int.from_bytes(patch[position:position + 3], "big")
        length = int.from_bytes(patch[position + 3:position + 5], "big")
        position += 5
        if start <= address <= start + length - 4:
            index = position + address - start
            require(patch[index:index + 4] == pack(0x4F464300), "Invalid chair flag")
            return patch[:index] + b"\x01" + patch[index + 1:]
        position += length
    raise ValueError("Chair flag missing from IPS")


def find_asset(name):
    # Only collect overrides used by the IPS. Never copy a full game extraction.
    for root in ("romfs", "resources/romfs", "build/romfs", "build/private-flowers/settings/romfs"):
        path = ROOT / root / name
        if path.is_file():
            return path
    if name == CHAIR:
        # Older builds staged the chair inside a per-title RomFS.
        # Only accept the known archive here, never an arbitrary cached override.
        for path in sorted((ROOT / "build").glob(f"**/romfs/{CHAIR}")):
            if not path.is_file() or path.stat().st_size != 0x38A0:
                continue
            if hashlib.sha256(path.read_bytes()).hexdigest() == LEGACY_CHAIR_SHA256:
                return path
    return None


def local_assets(options):
    if options.ips_only:
        return {}
    assets = {}
    flowers = find_asset(FLOWERS)
    if flowers:
        data = flowers.read_bytes()
        require(hashlib.sha256(data).hexdigest() ==
                "db6c75dd1d5cae4f40553d863278ad5e4f4f029228e4ad15a86ff44ab6d84e61",
                f"Invalid {flowers}. Regenerate Flowers.bin using tools/stage_flowers.py")
        assets[FLOWERS] = data
    elif options.flowers:
        raise ValueError("Missing Flowers.bin. Run python tools/stage_flowers.py PATH first.")
    else:
        print("Flowers.bin missing. 3D flowers disabled. Run python tools/stage_flowers.py PATH.",
              file=sys.stderr)

    chair = options.chair or find_asset(CHAIR)
    if chair:
        waves = chair.read_bytes()
        require(len(waves) == 0x38A0 and waves[:4] == b"CWAR" and
                struct.unpack_from("<I", waves, 12)[0] == len(waves), f"Invalid chair archive: {chair}")
        assets[CHAIR] = waves
    else:
        print(f"FroggyChair.bcwar missing. Add romfs/{CHAIR} or use --chair PATH.", file=sys.stderr)

    for name in assets:
        print(f"Including romfs/{name} for Luma3DS and Azahar", flush=True)
    return assets


def individual_profiles():
    """Use exact executable TIDs. An update-only game also accepts its install TID."""
    by_tid = {}
    for name in PROFILES:
        profile, _ = regions.load(name)
        tid = profile["title"]
        require(tid not in by_tid, f"Multiple revisions for {tid}. Select by --code instead.")
        by_tid[tid] = profile
    for profile in list(by_tid.values()):
        by_tid.setdefault(regions.title_id(profile), profile)
    return by_tid


def regional_profiles():
    """Luma and Azahar allow one code.ips per base title ID."""
    selected = {}
    for name in PROFILES:
        profile, _ = regions.load(name)
        title = regions.title_id(profile)
        version = int(profile["version"], 16)
        if title in selected:
            previous, other = selected[title]
            require(version != previous, f"Ambiguous revision for {title}: {other}, {name}")
            if version < previous:
                continue
        selected[title] = (version, name)
    return sorted(name for _, name in selected.values())


def install_files(title, patch, assets):
    luma = f"luma/titles/{title}"
    azahar = f"load/mods/{title}"
    files = {f"{luma}/code.ips": patch, f"{azahar}/exefs/code.ips": patch}
    for path, content in assets.items():
        for base in (luma, azahar):
            files[f"{base}/romfs/{path}"] = content
    return files


def package(name, files):
    output = ROOT / "dist" / "release"
    output.mkdir(parents=True, exist_ok=True)
    if name != "all-regions":
        for path, content in files.items():
            destination = output / name / path
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(content)
    archive = output / f"ACNL-WA-PlusPlus-{VERSION}-{name}.zip"
    with ZipFile(archive, "w", ZIP_DEFLATED) as bundle:
        for path, content in sorted(files.items()):
            bundle.writestr(path, content)
    print(archive.relative_to(ROOT), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--tid", type=str.upper, default="0004000000086300",
                      help="Build one title ID from --list (default: %(default)s)")
    mode.add_argument("--all-regions", action="store_true",
                      help="Build one ZIP with the newest matched revision per title ID")
    mode.add_argument("--code", type=Path, help="Select by SHA-256 of decompressed code.bin")
    mode.add_argument("--list", action="store_true", help="List supported titles and executable hashes")
    trace = parser.add_mutually_exclusive_group()
    trace.add_argument("--trace-tree", action="store_true",
                       help="USA original 1830 only, log one tree resource load to SD")
    trace.add_argument("--trace-town", action="store_true",
                       help="USA original 1830 only, record structure allocation failures and resource paths")
    parser.add_argument("--ips-only", action="store_true", help="Omit local RomFS files and their IPS features")
    parser.add_argument("--flowers", action="store_true", help="Require the locally generated Flowers.bin")
    parser.add_argument("--chair", type=Path, help="Local FroggyChair.bcwar file")
    parser.add_argument("--clang", default="clang")
    parser.add_argument("--lld", default="ld.lld.exe" if sys.platform == "win32" else "ld.lld")
    parser.add_argument("--objdump", default="llvm-objdump")
    parser.add_argument("--objcopy", default="llvm-objcopy")
    options = parser.parse_args()
    require(re.fullmatch(r"\d+\.\d+\.\d+", VERSION), "Invalid VERSION")
    if options.list:
        print("TID               Revision                  SHA-256")
        for tid, profile in sorted(individual_profiles().items()):
            print(f"{tid}  {profile['name']:<24}  {profile['sha']}")
        return
    if options.all_regions:
        names = regional_profiles()
    elif options.code:
        digest = hashlib.sha256(options.code.read_bytes()).hexdigest()
        names = [name for name in PROFILES if regions.load(name)[0]["sha"] == digest]
        if len(names) != 1:
            parser.error(f"No unique matching executable profile for {digest}")
    else:
        if not re.fullmatch(r"[0-9A-F]{16}", options.tid):
            parser.error("--tid requires a 16-digit hexadecimal title ID. See --list.")
        profile = individual_profiles().get(options.tid)
        if profile is None:
            parser.error(f"Unsupported title ID {options.tid}. See --list.")
        names = [profile["name"]]
    if options.ips_only and (options.flowers or options.chair):
        parser.error("--ips-only cannot be combined with --flowers or --chair")
    try:
        assets = local_assets(options)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    files = {}
    for name in names:
        profile, reference = regions.load(name)
        title = regions.title_id(profile)
        print(f"Building {name} for {title}", flush=True)
        with tempfile.TemporaryDirectory(dir=build) as work:
            patch = emit_patch(options, Path(work), profile, reference, assets)
        entries = install_files(title, patch, assets)
        require(files.keys().isdisjoint(entries), f"Duplicate install path for {title}")
        files.update(entries)
    package("all-regions" if options.all_regions else names[0], files)


if __name__ == "__main__":
    main()
