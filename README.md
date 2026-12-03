# Commander Keen 4: Secret of the Oracle → PlayStation 4

Static 16-bit MS-DOS x86 → C99 recompilation of *Commander Keen 4: Secret of the Oracle* (1991, `KEEN4E.EXE`) targeting **Linux (SDL2)** and **PlayStation 4 (OpenOrbis fPKG)**, with both a **Standard/FTP** edition and an **EutherPort** edition powered by `OrbisRecompProvisioner` + `fflate 0.8.2`.

> **No copyrighted game data is included** in this repository or in public PKG releases. You must supply your own copy of Commander Keen 4 (`KEEN4E.EXE`, `EGAGRAPH.CK4`, `GAMEMAPS.CK4`, `AUDIO.CK4`).

---

## Install with EutherPort (folder or ZIP)

1. Install **`CKeen4-PS4-EutherPort.pkg`** (`TITLE_ID`: `CKEP01991`) and launch **Commander Keen 4 EutherPort** on your PS4.
2. Scan the QR code or open the displayed local IP address on a phone or computer on the same Wi-Fi / LAN.
3. Choose your DOS `CKeen4/` folder or a ZIP containing it (up to 128 MiB; wrapper folders and lowercase filenames are supported).
4. Keep the browser page open until the transfer completes. The PS4 unpacks your files into `/data/CKeen4/EutherPort/` and launches Commander Keen 4 automatically. On subsequent launches, the game boots straight in.

---

## Install with FTP

1. Install **`CKeen4-PS4-FTP.pkg`** (`TITLE_ID`: `CKEN01991`).
2. Copy your own DOS game files (`KEEN4E.EXE`, `EGAGRAPH.CK4`, `GAMEMAPS.CK4`, `AUDIO.CK4`, and optionally `CONFIG.CK4`) into `/data/CKeen4/` on the PS4 via FTP.
3. Launch **Commander Keen 4**. Both editions (`CKEN01991` and `CKEP01991`) have separate Title IDs and can be installed side by side.

Saves (`SAVEGAM*.CK4`) and configuration (`CONFIG.CK4`) are stored in the same data directory.

---

## Controls (DualShock 4)

| Action | DualShock 4 | DOS Key |
| --- | --- | --- |
| Move / Look up-down | D-pad or Left Stick | Arrow keys |
| Jump | **Cross (×)** | `Ctrl` |
| Pogo Stick | **Circle (○)** | `Alt` |
| Fire (Neural Stunner) | **Square (□)** | `Space` |
| Status Screen / Confirm | **Triangle (△)** | `Enter` |
| Main Menu / Back | **Options** | `Esc` |
| Quick Save / Quick Load | **L1 / R1** | `F2` / `F3` |
| Dialog Yes / No | **L2 / R2** | `Y` / `N` |
| Virtual On-Screen Keyboard (Save / High Score) | **L3** | `F8` (Linux) |
| Toggle 4:3 Pillarbox / 16:9 | **R3** | — |
| Open / Close Cheat Menu | **L3 + R3** | `F9` (Linux) |

### In-Game Cheat Menu (`L3 + R3`)

Press **L3 + R3** together during play to pause and open the cheat menu (D-pad to navigate, **Cross** to toggle/select, **Circle** or **L3 + R3** to resume):
- **God Mode (Invincible):** Toggles Keen 4's native invincibility flag.
- **Level Select (Warp 00–18):** Use Left/Right to pick any of the 19 maps (*Shadowlands* through *BWB Megarocket*) and press **Cross** to warp immediately.
- **Free Items:** Grants 99 Neural Stunner shots, 99 of all 4 gems, and the Wetsuit.
- **Extra Lives (+5):** Adds 5 lives (up to 99).

---

## Architecture

1. **LZEXE v0.91 Unpacker:**
   - Offline tool [tools/unlzexe.py](tools/unlzexe.py) unpacks `KEEN4E.EXE` for static lifting.
   - Built-in C99 in-memory LZEXE v0.91 unpacker in [runtime/dos_runtime.c](runtime/dos_runtime.c) lets PS4 load the player's original packed `KEEN4E.EXE` directly.
2. **Static 16-bit x86 → C99 Lifter ([tools/lift_dos16.py](tools/lift_dos16.py)):**
   - Lifts 696 functions (38,275 instructions) from `KEEN4E_unpacked.exe` into C99 chunks + `dispatch.c` using system `libcapstone.so.5`.
   - Lightweight 16-bit fallback interpreter ([runtime/dos_interp.c](runtime/dos_interp.c)) handles dynamically generated compiled scalers (`VW_CompileScaler`) and indirect targets seamlessly.
3. **Hardware Emulation ([runtime/](runtime/)):**
   - **Planar EGA (`hw_ega.c`):** 256 KB 4-plane VRAM, EGA latches, Write Modes 0–3, CRTC start address + stride, Attribute Controller 16-color palette & horizontal pel panning (0–7 px) for John Carmack's Adaptive Tile Refresh.
   - **PIT & Keyboard (`hw_pit_kbd.c`):** 8253 PIT channel 0 (`INT 08h`), channel 2 PC Speaker divider, 8042 keyboard scancodes (`INT 09h`), BIOS `INT 16h`.
   - **Audio (`hw_audio.c`):** 9-channel 2-operator OPL2/AdLib FM synthesizer (`0x388/0x389`) + PC Speaker square-wave fallback mixed directly to 48 kHz stereo S16.
   - **DOS & XMS (`dos_int21.c`, `dos_runtime.c`):** Case-insensitive DOS file I/O (`lseek`-based, PS4 ABI-safe), conventional MCB allocator, and 2 MB XMS driver (`INT 2Fh`).
4. **Platform HAL ([hal/](hal/)):**
   - **Linux:** SDL2 4:3 window + 48 kHz SDL2 Audio + `--headless --frames N --screenshot out.ppm`.
   - **PS4:** Triple-buffered 1080p `SceVideoOut` (`WB_ONION` DirectMemory, 4:3 pillarbox LUT blit), 48 kHz `SceAudioOut` on `scePthread`, and `ScePad`.

---

## Building from Source

Place your own `KEEN4E.EXE`, `EGAGRAPH.CK4`, `GAMEMAPS.CK4`, and `AUDIO.CK4` in `data/CKeen4/`.

### 1. Unpack & Lift `KEEN4E.EXE`

```bash
python3 tools/unlzexe.py data/CKeen4/KEEN4E.EXE extracted/KEEN4E_unpacked.exe
python3 tools/lift_dos16.py extracted/KEEN4E_unpacked.exe generated/
```

### 2. Build & Test on Linux (SDL2)

```bash
cmake -B build -G Ninja
cmake --build build -j$(nproc)

# Play interactively
./build/keen4_recomp

# Automated headless test
./build/keen4_recomp --headless --auto-keys --frames 1300 --screenshot build/test.ppm
```

### 3. Build PS4 Standard / FTP PKG (`CKEN01991`)

```bash
export OO_PS4_TOOLCHAIN=/opt/openorbis/OpenOrbis/PS4Toolchain
cmake -S . -B build-ps4 -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/openorbis.cmake -DBUILD_PS4=ON
cmake --build build-ps4 -j$(nproc)
python3 tools/package-ps4.py
# Output: dist/CKeen4-PS4-FTP.pkg (validated 29/29 [OK])
```

### 4. Build PS4 EutherPort PKG (`CKEP01991`)

```bash
export OO_PS4_TOOLCHAIN=/opt/openorbis/OpenOrbis/PS4Toolchain
cmake -S . -B build-ps4-eutherport -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE=cmake/openorbis.cmake \
  -DBUILD_PS4=ON -DEUTHERPORT=ON \
  -DEUTHERPORT_ROOT=/path/to/OrbisRecompProvisioner
cmake --build build-ps4-eutherport --target keen4_recomp -j$(nproc)
python3 tools/package-ps4.py --eutherport
# Output: dist/CKeen4-PS4-EutherPort.pkg (validated 29/29 [OK])
```

---

## Credits & Notices

- *Commander Keen 4: Secret of the Oracle* is copyright © id Software / Apogee Software.
- EutherPort network installer uses [OrbisRecompProvisioner](https://github.com/NichlasEk/OrbisRecompProvisioner) and embeds **fflate 0.8.2** (MIT License — see [eutherport/fflate-LICENSE](eutherport/fflate-LICENSE)).
- PS4 toolchain: [OpenOrbis PS4 Toolchain](https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain).
