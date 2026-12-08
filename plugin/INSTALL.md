# ATS Archipelago Plugin — Build & Install Guide

## What This Is

`ats_archipelago.dll` is a C++ plugin loaded by American Truck Simulator via the
official SCS SDK plugin system. It detects game events (deliveries, city arrivals,
level-ups, engine damage for Death Link) and applies Archipelago money/XP grants
directly to live game memory.

---

## Pre-built Release (Recommended)

If a pre-built DLL is available in the GitHub Releases tab:

1. Download `ats_archipelago.dll` from the latest release.
2. Copy it to:
   ```
   <Steam>\steamapps\common\American Truck Simulator\bin\win_x64\plugins\
   ```
   Create the `plugins\` folder if it does not exist.
3. Launch ATS — no further configuration needed.

---

## Building From Source

### Prerequisites

| Tool | Version | Notes |
|------|---------|-------|
| CMake | 3.20+ | https://cmake.org/download/ |
| Visual Studio | 2022 (Community OK) | With "Desktop development with C++" workload |
| SCS SDK | Latest | See below |
| nlohmann/json | 3.11+ | See below |

### Step 1 — Download the SCS SDK

1. Go to: https://modding.scssoft.com/wiki/SDK
2. Download the SDK archive.
3. Extract it so the file `include/scssdk_telemetry.h` exists.
4. Copy or move the contents to:
   ```
   plugin/vendor/scs_sdk/
   ```
   Final structure:
   ```
   plugin/vendor/scs_sdk/include/scssdk_telemetry.h
   plugin/vendor/scs_sdk/include/amtrucks/scssdk_telemetry_ats.h
   plugin/vendor/scs_sdk/include/eurotrucks2/scssdk_eut2.h
   ...
   ```

### Step 2 — Download nlohmann/json

1. Go to: https://github.com/nlohmann/json/releases/latest
2. Download `json.hpp` (single-header file).
3. Place it at:
   ```
   plugin/vendor/nlohmann/json.hpp
   ```

### Step 3 — Configure and Build

Open a **x64 Native Tools Command Prompt for VS 2022**, navigate to the
`plugin/` directory, and run:

```bat
cmake -B build -A x64
cmake --build build --config Release
```

The output DLL will be at:
```
plugin/build/Release/ats_archipelago.dll
```

### Step 4 — Install

**Option A — CMake install:**
```bat
cmake --install build --prefix "C:\Program Files (x86)\Steam\steamapps\common\American Truck Simulator"
```

**Option B — Manual copy:**
Copy `plugin/build/Release/ats_archipelago.dll` to:
```
<ATS install folder>\bin\win_x64\plugins\ats_archipelago.dll
```

---

## Verifying the Plugin Loaded

After installing and launching ATS:

1. Open the ATS game log at:
   ```
   %USERPROFILE%\Documents\American Truck Simulator\game.log.txt
   ```
2. Search for `[ATS-AP]` — you should see:
   ```
   [ATS-AP] Archipelago plugin initializing v1.0.0
   [ATS-AP] Communication folder: C:\Users\<you>\Documents\American Truck Simulator\archipelago
   [ATS-AP] Archipelago plugin initialized. Waiting for Python client...
   ```

---

## Communication Files

The plugin creates and uses these files in:
```
%USERPROFILE%\Documents\American Truck Simulator\archipelago\
```

| File | Written by | Read by | Purpose |
|------|-----------|---------|---------|
| `events.json` | Plugin (C++) | Client (Python) | Game events: deliveries, city visits, level-ups, engine wear |
| `items.json` | Client (Python) | Plugin (C++) | Grant totals, save money/XP/visited cities (scanner ground truth), win condition |
| `slot_data.json` | Client (Python) | Plugin (C++) | Player options from Archipelago server |
| `learned_addresses.json` | Plugin (C++) | Plugin (C++), `tools/ats_address_finder.py` | Per-game-build instruction addresses + code signatures (see "After a game update") |

---

## Troubleshooting

**Plugin not loading:**
- Confirm the DLL is in `bin\win_x64\plugins\` (not `bin\win_x64\` directly).
- Check `game.log.txt` for errors.
- Ensure ATS is fully updated (plugin targets latest SDK version).

**Events not appearing:**
- Confirm the Python client (`ATSClient.py`) is running and connected.
- Confirm the `archipelago\` folder exists in your ATS documents folder.

**State-unlock progression (logic mode):**
- State locking is enforced by the AP client and world logic, not the game: you
  can physically drive anywhere, but city and state first-visit checks in a
  locked state are held by the client and released when you receive the matching
  `Unlock <State>` item. No in-game enforcement or coordinate calibration is
  involved, so nothing here can break on a game update.

**After a game update (`ADDR money FAIL@ ...`, or xp/city, in `game.log.txt`):**

Every ATS update moves the three game instructions the plugin hooks (money
write, XP write, visited-city counter write). **This recovers itself; no Cheat
Engine needed.** Since v2.25.0 the plugin tries, in order:

1. **`addresses.json`**: a manual override, if you created one (below).
2. **What it learned for this exact game build** last time
   (`learned_addresses.json`, keyed by a build fingerprint the log prints as
   `Game build fingerprint: ...`).
3. **The built-in address** (only valid for the build it was written for).
4. **Signature prediction**: it searches the new `amtrucks.exe` for the code
   around each instruction as it looked in an earlier build. Addresses move by
   unpredictable amounts between builds, but the surrounding code is usually
   80-95% identical. A match is used only when it is strong and clearly
   better than any alternative. Log: `signature lookup: ... -> <address>`.
5. **Scan and learn**: the value scanners find the live values (money/XP from
   your save; the visited-city counter from your save's city list). Then a
   hardware write-watchpoint catches the instruction that writes them, which is
   what Cheat Engine's "find out what writes to this address" does. Log:
   `LEARNED money write instruction: RVA ...`. From the next launch on, that
   build breaks on the instruction directly.

Notes:
- Until an address is found (usually your first delivery, fuel stop or new
  city after launching on a new build), grants are delivered by patching your
  save while the game is closed, so nothing is lost.
- The money/XP scanners need a non-trivial balance (money > $1,000). The city
  scanner needs at least two visited cities in your save.
- `/status` in the client shows the build fingerprint and where each address
  came from (`builtin`, `learned`, `signature`, `override`, `aob`).
- **Share `learned_addresses.json`.** It holds no personal data, only game
  addresses and code bytes per build. Dropping another player's copy into
  your `archipelago` folder gives you their learned addresses and signatures.
- For maintainers: `python tools/ats_address_finder.py history learned_addresses.json`
  shows how each instruction moved across recorded builds.
  `python tools/ats_address_finder.py find amtrucks.exe learned_addresses.json --write addresses.json`
  predicts addresses for an exe offline, with the same matcher as the DLL.

**Optional manual override** (`Documents\American Truck Simulator\archipelago\addresses.json`):

```json
{
  "money_rva": "0x76DA69",
  "xp_rva":    "0x41FE66",
  "city_rva":  "0x41A9DF"
}
```

Values are RVAs (absolute address minus the `amtrucks.exe base=` value the
plugin logs at startup), as hex strings. Each must point at a memory-store
instruction of the right size (8 bytes for money/city, 4 for XP) or it is
ignored. No DLL rebuild needed; restart ATS.
