# ACNL:WA++

This is a mod pack that extends feature to Animal Crossing New Leaf : Welcome Amiibo like Outdoor furniture, 60FPS and 3D flowers. The unused Census has been replaced temporarily to toggle settings for this mod. 

Each enabled screen gets an extra draw between game updates when the hardware keeps up. The bottom screen smooths menu motion and fades using the same pose history method as the top screen. Game logic, input and animation clocks keep their native cadence. Stutters are still possible, especially with both options on.

## Download

[Download ACNL:WA++ from GitHub Releases](https://github.com/rydoginator/acnl-wa-plus-plus/releases). Under **Assets**, download the ZIP ending in `-all-regions.zip` and extract it. For a single region, see the [build table](#choose-your-build).

## Choose your build

Use the active game revision, including its update. The original edition requires its Welcome amiibo update. The separately sold Welcome amiibo edition uses a different title ID.

| Region | Original | Welcome amiibo |
| --- | :---: | :---: |
| USA | <img src="resources/green.png" width="16" alt="Matched" title="0004000000086300"> | <img src="resources/white.png" width="16" alt="Unmatched" title="0004000000198E00"> |
| Europe | <img src="resources/green.png" width="16" alt="Matched" title="0004000000086400"> | <img src="resources/white.png" width="16" alt="Unmatched" title="0004000000198F00"> |
| Japan | <img src="resources/green.png" width="16" alt="Matched" title="0004000000086200"> | <img src="resources/white.png" width="16" alt="Unmatched" title="0004000000198D00"> |
| Korea | <img src="resources/green.png" width="16" alt="Matched" title="0004000000086500"> | <img src="resources/white.png" width="16" alt="Unmatched" title="0004000000199000"> |

Green indicates a matching build. White indicates no matching build.

<details>
<summary>Show title IDs (TIDs) for individual builds</summary>

| Region | Original | Welcome amiibo |
| --- | --- | --- |
| USA | `0004000000086300` | `0004000000198E00` |
| Europe | `0004000000086400` | `0004000000198F00` |
| Japan | `0004000000086200` | `0004000000198D00` |
| Korea | `0004000000086500` | `0004000000199000` |

</details>

The all-regions ZIP includes the original edition with its update in all four regions. For the separately sold Welcome amiibo edition, it includes the USA base game and the European, Japanese and Korean updates.

The base game and update install to the same folder, so only one patch fits per edition and region. If you play the unupdated Welcome amiibo edition in Europe, Japan or Korea, use the base TID in the table above. The USA Welcome amiibo update is unmatched.

Each patch targets one executable. Installing an IPS on the wrong revision can crash at startup. The two European update profiles have only partial module verification. Gameplay testing is pending.

## Install

Back up your save and close the game. Remove conflicting code patches and old exheader overrides. Check your [game revision](#choose-your-build), then copy the folder for your platform directly from the ZIP.

### Nintendo 3DS (Luma3DS)

1. Enable **Game patching** in Luma3DS.
2. Copy the `luma` folder to the root of your SD card. Merge it with the existing `luma` folder if prompted.

If you use [Vapecord 3.4.2](https://github.com/RedShyGuy/Vapecord-ACNL-Plugin/releases/tag/v3.4.2), follow its upgrade instructions for removing the old Vapecord font override. Keep the plugin enabled. Its loading indicator may appear later or finish before the message font is ready.

### Azahar

1. In Azahar, open the **File** menu and select the option shown below to open your user folder.

   ![Azahar File menu showing how to open the user folder](resources/azahar_user.png)

2. Copy the `load` folder into the user folder that opens. If a `load` folder already exists, merge the two so you don't end up with `load/load`.

### Verify the installation

Launch the game normally and open **Census** to check the mod version. Avoid loading a savestate from a different build.

### Switching between vanilla and WA++

Save and close the game before disabling the patch. Vanilla leaves the furniture and item files alone. You can save in vanilla as often as you like, rename the town or import a furniture file from another town. Back up the entire save before editing or replacing any files.

WA++ reads version 3 and 4 banks and uses the file's sequence number to pick the newest valid copy. The garden's counter can be higher or lower. Loading leaves both banks untouched. The next successful WA++ save updates all existing stores, including areas you didn't visit, and writes the current town tag. The old town filename `furniture.dat` still works when `fg_furniture.dat` is absent.

The town tag helps identify interrupted writes. If a bank is exactly one native save ahead and has the current town's tag or no tag, WA++ treats it as pending and looks for the other bank. A version 3 import has no tag, so that one case is indistinguishable from an unfinished local save. A different town's tagged bank can load even at that counter. Temporary SD files never supply committed rows.

If you edit a bank, recalculate its checksum. WA++ also checks the file size, format and records. A checksum catches accidental changes. Anyone can recalculate it, so only import files from sources you trust. Older WA++ builds may not read version 4 banks.

### Uninstall

Pick up displayed items, save, and close the game. Remove the installed patch and any optional assets. Keep the furniture and item data files with your save.

## Build

Use Python 3.10+ and LLVM with `clang`, `ld.lld`, `llvm-objcopy` and `llvm-objdump` on PATH. The release build uses Clang 23.1.6 targeting ARMv6K and freestanding C++17. The checked-in profiles suffice for compilation.

```powershell
python build.py --list
python build.py --tid 0004000000086300
python build.py --all-regions
```

`--all-regions` creates one ZIP for all supported regions. Drag `luma` to the SD card root or `load` to the Azahar user folder.

All builds go to `dist/release/`. The builder automatically includes `romfs/Fg/Bcres/Flowers.bin` and `romfs/Sound/FroggyChair.bcwar` in both folders when available. Use `--ips-only` for a patch-only ZIP.

For an individual build, copy the TID for your region and edition from the [title ID table](#choose-your-build). The original edition accepts either its game TID or its update TID. For the separately sold Welcome amiibo edition, use the update TID if you installed the update. The ZIP uses the game TID for both install paths.

To select a profile by SHA-256, run `python build.py --code PATH` with your decompressed executable. Unknown revisions are rejected.

To generate the flower pack, run `python tools/stage_flowers.py PATH` with your local extraction containing `Base/romfs` and `1.5/romfs`. The builder picks up the generated pack automatically. Use `--flowers` to require it or `--chair PATH` to select a different compatible chair archive. If neither asset is available, the builder warns and creates a patch-only ZIP.

## Technical specifications

These numbers are from the USA original update, title `0004000000086300`. The code sizes come from the ARM image. The scene budgets below come from the allocator code. Actual free memory changes as the game loads a town, event, visitor or building. One KiB is 1,024 bytes.

### How much code fits?

**The normal USA main code area has 844 bytes left.** The Old 3DS startup budget is 224 KiB, split into 96 KiB for executable code and read-only data and 128 KiB for writable data. Hook gateways take the last 2 KiB of the executable area.

| Area | Start address | Capacity in bytes | Used | Free |
| --- | --- | ---: | ---: | ---: |
| Main code, constants and debug descriptor | `0x00AFA000` | 96,256 | 95,412 | 844 |
| Hook gateways and displaced instructions | `0x00B11800` | 2,048 | Reserved | â€” |
| Initialized and zero-filled data | `0x00B12000` | 131,072 | 130,268 | 804 |
| Census settings, screen hooks, heap setup and file access | `0x005D10F8` | 5,808 | 5,789 | 19 |
| Flower reader and player model lookup | `0x002CB9E8` | 1,224 | 1,184 | 40 |

The last two sections reuse separate functions in the game's executable. Their free bytes can't extend the main section. The main section contains 95,356 bytes of code and constants plus a 56-byte debug descriptor. Writable data consists of 8,800 initialized bytes and 121,468 bytes cleared at startup. Initialized data also has its own 12 KiB limit. Adding a large static array can exhaust writable space even if the code still fits.

The separate game framework allocation is 32 KiB, up from 16 KiB. Each screen gets its own history so opening a menu cannot evict world poses. The top screen reserves four transform histories per model group for heads, face accessories, caps, helmets, custom hats and worn flowers. This keeps scenery from evicting the previous pose of a pair of glasses between draws. The allocation stays at 32 KiB even when both switches are off.

### How the IPS starts

Clang builds freestanding C++17 for ARMv6K with VFPv2, hard-float calling conventions and size optimization (`-Oz`). Most code uses ARM instructions. The native bindings, placement storage and filesystem wrappers use Thumb. The USA profile has 212 hook entries sharing 192 addresses. The builder resolves the sites from the selected profile before linking.

The builder stores the compressed payload in runs of repeated bytes in the game image. An 872-byte startup routine collects the fragments, restores the original fills, expands the code and initialized data, and clears the remaining writable space. It maps the same physical pages within ARM branch range and synchronizes the caches. The compressed stream uses temporary space in that allocation. Neither the IPS file size nor the compressed size tells you how much more code will fit.

The build checks the section boundaries, gateway overlap, packed storage and page-rounded startup allocation separately. A change that fits USA can still overflow another revision. See [payload.ld](ips/gameplay/payload.ld), [packed.py](tools/packed.py) and [stock.S](ips/gameplay/stock.S).

### Placements, actors and models

A chair can stay saved while its actor and model are unloaded. The placement tells the game where the chair belongs. The actor handles interaction, and the model bank holds the resources needed to draw it. Those have separate limits.

| Resource | Cost or limit | What it covers |
| --- | ---: | --- |
| Placement record | 8 bytes | Item ID, flags, tile, orientation, state and layer information |
| Area record array | 2,048 rows, 16 KiB | A save image adds a 32-byte header. The permanent file holds two images, 32,832 bytes total. |
| Acre | 64 pieces | A piece counts in every acre its footprint covers, even off screen. Moving within a full acre is allowed. |
| Runtime placement list | 96 bytes per node | Full pool of 2,096 nodes uses 196.5 KiB. Visit pools can be smaller. |
| Native furniture actor (`AcFtr`) | 2,944 bytes | Object storage only. Town can request up to three additional actors for processes that don't need a model bank. |
| Full model bank | 96,000 bytes for the model | Two 1,000-byte VRAM control heaps and three allocator headers bring the extended-heap cost to 98,048 bytes. The general budget allows 100 KiB per bank for alignment. |
| VRAM per bank | 26,000 bytes | The manager alternates 20,500 and 5,500 bytes between VRAM A and B. The capacity check keeps 192 KiB free on each side. |
| Shared preview | 32 native tags | The expanded budget allows 90 KiB of workspace per tag plus bookkeeping. Actual heap requests vary by model. Matching placements can share a resource while keeping separate transforms. |

The USA town capacity table allows **38 slots**. Main Street targets 16, the island 12 and each campground 20, including native occupants. The manager checks contiguous heap space and VRAM before requesting banks. In an offline Old 3DS town, the furniture manager waits for houses and other native structures to finish loading before allocating model banks or TV resources. It still targets three stage banks and up to two additional banks based on the remaining contiguous structure heap. The expanded New 3DS path can move banks to a separate model heap. The installed actor count and available banks determine how many full actors the streamer can use.

For example, five actor objects use 14,720 bytes. Five full banks budget another 500 KiB of RAM and 130,000 bytes of VRAM. Raising the actor count alone won't make 64 unique models fit on screen.

### Sound and music

| Resource | Memory budget | When it applies |
| --- | ---: | --- |
| Movement and storage sounds | 136 KiB, then 120 KiB | Offline loading retries with fewer sounds. An optional plant sequence can add 6 KiB. |
| Instrument and gyroid sounds | Up to 512 KiB on the small-heap path | Town can start with a 256 KiB page and request a second after a failed load. Smaller heaps can load individual waves. |
| Extended town audio | Up to 1,280 KiB | Uses the beginning of the extra linear allocation. This can hold the native gyroid archive and sequences. |
| TV sound | Two 128 KiB buffers | The buffers alternate. The TV also needs graphics resources and allocator space. |
| Stereo playback state | 816 bytes per slot, 204 KiB for 256 | Tracks song selection, timing and item state. The fallback pool retries down to 32 slots. Small visit pools allow at most 16. These are state slots, not simultaneous audio channels. |

The audio paths reuse the game's sound archive and requests. Several rows describe alternatives or subdivisions of one allocation. Adding every row together would overstate the memory required.

### Old 3DS and New 3DS

Old 3DS uses the stock application memory budget. New 3DS checks the actual application limit and committed memory before reserving extra pools. Even on New 3DS, a launch can use the smaller path. The two main extension sizes split as follows.

| Extra linear memory | Audio | Shared model and TV heap |
| ---: | ---: | ---: |
| 3 MiB | 1.25 MiB | 1.75 MiB |
| 8 MiB | 1.25 MiB | 6.75 MiB |

The allocator retries smaller sizes if contiguous memory is scarce. A separate optional 1,216 KiB reservation provides space for the visitor heap, leaving one 4 KiB page for native tasks. None of these allocations increases the IPS code limit.

**Letters and catalog menus** share the native 3,776 KiB UI heap. Reading a letter requires room for the stationery archive and a second 128 KiB image at the same time. WA++ keeps the full UI heap on both systems.


**Opening the gate** leaves a 60 KiB shadow allocation pending on the stage heap. On Old 3DS, WA++ still transfers 608 KiB from device to normal memory for the indoor module. It loads the 265 KiB grip animation bank into the existing `SystemDebugRootHeap` if the heap matches and has enough contiguous space. The fallback uses `SystemHeap` only if it can leave 256 KiB free. The native request frees the bank on teardown. Extended New 3DS sessions still use the visitor heap.

## Special Thanks

- [RedShyGuy and the acnl-decomp contributors](https://github.com/RedShyGuy/acnl-decomp) for documenting how New Leaf loads and renders furniture.

## License

GPL-2.0-or-later. See [LICENSE](LICENSE) and [component notices](notices/).

## 3D Flowers

The build uses `romfs/Fg/Bcres/Flowers.bin` for shared flower models, textures and per-season adjustments. These models can be found in places such as the Museum insect room. ACNL reads the original seasons from the game. If the native loader cannot find the pack, the patch also checks the same path under the game's Luma title folder on the SD card. Enter and exit a building after enabling 3D flowers. Missing or unrecognized data leaves the original models in place.

Only flowers using a 3D model can rotate. Switching the option off restores the native orientation and disables grabbing. Saved angles return when the 3D models load again.

The installer backs up matching legacy overrides. For manual upgrades, move only the previously generated Season00 through Season22 overrides out of the mod folder first.
