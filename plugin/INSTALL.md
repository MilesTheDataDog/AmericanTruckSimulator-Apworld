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
| `items.json` | Client (Python) | Plugin (C++) | Grant totals, save money/XP (scan seed), win condition |
| `slot_data.json` | Client (Python) | Plugin (C++) | Player options from Archipelago server |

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

**Money/XP/city addresses failed to verify after a game update:**
- `game.log.txt` will show `ADDR money FAIL@ ...` (or xp/city) with the bytes
  found at the old address. This means the game update moved the instructions.
- **This recovers itself — no action needed.** When the hard-coded addresses
  break, the plugin runs an automatic value scanner: the client sends your
  exact money/XP (read from your save), the plugin scans game memory for those
  values, and confirms the live address the first time your money changes
  (a delivery, fuel stop, etc.). Live grants resume automatically, on any game
  version. The log shows `Money address FOUND via value scan @ ...` and
  `/status` reports `Money ptr ready: True (via scan)`.
  - Until the scanner locks on (usually your first delivery after launch),
    grants are delivered by patching your save while the game is closed, so
    nothing is ever lost.
  - The scanner needs a non-trivial balance to work (money > $1,000); a
    brand-new profile with almost no cash locks on once you earn some.
  - XP also has a byte-pattern search. Since v2.24.0 it is used only when the
    pattern matches exactly once and the value being written looks like XP;
    otherwise the log says `AOB ambiguous` / `implausible value` and the value
    scanner handles XP instead.
  - The visited-city counter has **no** scanner. If `ADDR city FAIL@` appears,
    city checks still fire from delivery hints, truck position and save-file
    polling (on save/sleep), just not the instant you pass through a city.
    Restore instant detection with `city_rva` below.
- **Optional manual override** (skips the scan, instant from the first launch):
  find the new instruction addresses (Cheat Engine: "money increase" /
  "XP write" / "visited-city count write") and create
  `Documents\American Truck Simulator\archipelago\addresses.json`:

  ```json
  {
    "money_rva": "0x76DA69",
    "xp_rva":    "0x41FE66",
    "city_rva":  "0x41A9DF"
  }
  ```

  Values are RVAs (absolute address minus the `amtrucks.exe base=` value the
  plugin logs at startup), as hex strings. No DLL rebuild needed — restart ATS.
