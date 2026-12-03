# Projektplan: Commander Keen 4 (Secret of the Oracle) → PlayStation 4 (Statisk Rekompilering + EutherPort)

> **Arbetskatalog:** `/run/media/nichlas/Liteon500MB/CKeen4_2_PS4`  
> **Mål:** Porta *Commander Keen 4: Secret of the Oracle* (1991, MS-DOS 16-bit x86 EGA, `KEEN4E.EXE`) till **Linux (SDL2)** och **fysisk PlayStation 4 (OpenOrbis fPKG)** via **statisk x86 → C99-rekompilering**, samt bygga en **EutherPort-utgåva** med inbyggd lokal nätverksinstallatör (`OrbisRecompProvisioner` + `fflate`).

---

## 1. Inventering av källdata (redan på plats i `data/CKeen4/`)

| Fil | Storlek | SHA-256 | Roll |
| --- | ---: | --- | --- |
| `KEEN4E.EXE` | 102 355 B | `e4c433af6ceda12daf166b488ff7bf7006e2f0e4aedc206c9b39d2633087b9fb` | MS-DOS MZ, **LZEXE v0.91-komprimerad** |
| `EGAGRAPH.CK4` | 487 332 B | `b424f8b18bdd0ca78794dca7bc887a7d2e77924807bb797cdbdf07e21a002069` | Huffman-komprimerad EGA-grafik (tiles, sprites, fonter, bilder) |
| `GAMEMAPS.CK4` | 99 040 B | `01186f8cb99257b69a4f475186deb9ba79b872ed52378131c79c21f6344753ea` | Carmack + RLEW-komprimerade nivåkartor |
| `AUDIO.CK4` | 33 325 B | `66dcf6070a4bc5c8933815b15dab7145ddcccb959f8f43af2a0449b085a04366` | PC Speaker SFX, AdLib (OPL2) SFX & IMF-musik |
| `CONFIG.CK4` | 543 B | `f7b7616d17229a37cba2c0a992aad99c6049ef190a66301d82392ec000595cc6` | Sparade kontroller och ljudinställningar |

> **Upphovsrättsregel:** `data/`, `extracted/`, `generated/`, `build/`, `build-ps4/`, `dist/` och eventuella uppackade `.EXE`/`.CK4`-filer får **aldrig** committas till git. Lägg till dem i `.gitignore` från dag 1.

---

## 2. Arkitekturöversikt

```
KEEN4E.EXE (LZEXE v0.91)
   │
   ▼  [Steg 1: tools/unlzexe.py]
extracted/KEEN4E_unpacked.exe  (~250 KB ren 16-bit real-mode MZ)
   │
   ▼  [Steg 2: tools/lift_dos16.py — Capstone CS_MODE_16 → C99]
generated/chunk_*.c + generated/dispatch.c + generated/relocs.h
   │
   ▼  [Steg 3: runtime/ — 16-bit x86 CPU + 1 MB DOS-minne + HW-emulering]
   ├── dos_cpu.h / dos_runtime.c   (AX..SP, CS/DS/ES/SS, flags, far-call dispatch, INT-dispatch)
   ├── dos_int21.c                 (DOS-filsystem, MCB-minnesallokator, PSP, kommandorad)
   ├── hw_ega.c                    (Planar EGA 4-plan 256 KB VRAM, CRTC start address, pel panning,
   │                                EGA latches, write modes 0-3, 16-färgers palett → 320×200 RGBA)
   ├── hw_pit_kbd.c                (8253 PIT timer INT 08h / 70 Hz & 140 Hz IMF-tick,
   │                                8042 keyboard scancodes INT 09h)
   └── hw_audio.c                  (OPL2/AdLib YM3812 port 0x388-0x389 + PC Speaker port 0x61 → 48 kHz PCM)
   │
   ▼  [Steg 4: hal/ — Plattforms-HAL]
   ├── hal/hal_sdl2.c              (Linux: SDL2 fönster 4:3 integer/aspect, SDL2 Audio, tangentbord, --headless)
   └── hal/hal_ps4.c               (PS4: SceVideoOut 1080p 4:3 pillarbox, SceAudioOut 48 kHz, ScePad DualShock 4)
   │
   ▼  [Steg 5: EutherPort + OpenOrbis fPKG]
   ├── StarCraft/Jazz-mönster: standard-PKG (FTP `/data/CKeen4/`)
   └── EutherPort-PKG (`OrbisRecompProvisioner` + `fflate 0.8.2` → `/data/CKeen4/EutherPort/`)
```

---

## 3. Genomförandefaser (steg för steg)

### Fas 1: Uppackning & binäranalys av `KEEN4E.EXE`
1. Skriv ett litet rent Python-verktyg `tools/unlzexe.py` (eller använd öppen `unlzexe`-algoritm för LZEXE v0.91) som packar upp `data/CKeen4/KEEN4E.EXE` till `extracted/KEEN4E_unpacked.exe`.
2. Verifiera MZ-headern (`e_cs`, `e_ip`, `e_ss`, `e_sp`, relocation-tabell, antal kodsegment och datasegment).
3. Identifiera de inbäddade resurstabellerna i `KEEN4E_unpacked.exe` (`EGAHEAD`, `MAPHEAD`, `AUDIOHED`, `EGADICT`, `AUDIODCT` — i Keen 4 är dessa länkade direkt i `.EXE`-filens datasegment, vilket gör att statisk rekompilering av `.EXE` automatiskt får med dem i DOS-arenan!).
4. Kontrollera att spelets `CS:IP`-ingångspunkt och Borland C startup (`c0l.obj`, large memory model) disassembleras rent med Capstone (`CS_ARCH_X86, CS_MODE_16`).

### Fas 2: 16-bitars x86 → C99 statisk lyftare (`tools/lift_dos16.py`)
1. Bygg en rekursiv + linjär kontrollflödes-disassembler för 16-bitars real-mode x86 (`CS:IP` + `seg:off` relocations från MZ-headern).
2. Lyft alla nåbara funktioner till C99 i `generated/chunk_*.c` + en `generated/dispatch.c` som mappar linjär adress `(seg << 4) + off` (eller `(seg, off)`) → C-funktion.
3. Stöd för:
   - Alla 16-bitars/8-bitars ALU-, shift-, mul/div-, `REP MOVSW/MOVSB/STOSW/STOSB`-, `LODSB/SCASB`- och stränginstruktioner (Keen 4 använder mycket `REP MOVSW` mot EGA-VRAM och LZ/Carmack/RLEW-dekomprimering!).
   - Segment-override (`ES:`, `CS:`, `SS:`) och far calls (`CALL FAR`, `RETF`, `IRET`).
   - Port I/O (`IN AL, DX`, `OUT DX, AL`, `OUT DX, AX`) → anropar `dos_io_in8/out8/out16()` för EGA (`0x3C0..0x3DF`), AdLib (`0x388..0x389`), PIT (`0x40..0x43`), PIC (`0x20`), Keyboard (`0x60..0x64`), PC Speaker (`0x61`).
   - `INT n` → anropar `dos_int(cpu, n)` (främst `INT 10h` video, `INT 21h` DOS, `INT 33h` mus-stub, `INT 16h` tangentbord, `INT 67h` EMS / `INT 2Fh` XMS-stub).
   - **Viktigt:** `KEEN4E.EXE` använder Borland-overlays? (Nej, Keen 4 har inte overlays utan använder **ID_MM** som allokerar konventionellt minne + valfritt EMS/XMS — emulera ~580 KB fritt konventionellt minne + enkel 2 MB XMS-drivrutin via `INT 2Fh AX=4300h/4310h` så ID_MM blir supernöjd utan diskswap!).
   - **Self-modifying code / dynamiska hopp:** Keen 4:s berömda **compiled scalers** (`ID_VH` / `VW_ScalePost`) genererar ibland små x86-maskinkodssnutter i RAM för skalning i intro/stjärnfält! Planera för endera:
     - En lättvikts 16-bitars fallback-interpreter i `runtime/dos_interp.c` när `dispatch` träffar en adress i heap/data-RAM (helt generell och fångar alla dynamiska scalers automatiskt!), **eller**
     - Direkt HLE-hook på `VW_CompileScaler` / `ID_VH` om man vill ha maximal hastighet. *(Rekommendation: ha en liten 16-bitars fallback-interpreter i `dos_interp.c` — det räddar alla indirekta hopp och compiled scalers på en gång!)*

### Fas 3: Hårdvaruemulering (EGA + PIT + Tangentbord + OPL2/PC Speaker)
Detta är hjärtat i Keen 4 — John Carmacks **Adaptive Tile Refresh** kräver korrekt EGA-hårdvara:
1. **EGA (`runtime/hw_ega.c`):**
   - 256 KB planar VRAM (4 bitplan × 64 KB) mappat på DOS-segment `0xA000`.
   - **EGA Read/Write-lägen 0, 1, 2, 3**, Map Mask (`0x3C4/0x02`), Read Map Select (`0x3CE/0x04`), Bit Mask (`0x3CE/0x08`), Set/Reset + Enable Set/Reset, Data Rotate/Function Select, samt **4×8-bitars EGA-latches** (helt avgörande för Carmacks snabba tile-kopiering i Write Mode 1!).
   - **CRTC (`0x3D4/0x3D5`):** Start Address High/Low (`0x0C/0x0D`) för mjuk hårdvaruskrollning, Offset/Row stride (`0x13`), samt **Attribute Controller (`0x3C0`):** Horizontal Pel Panning (`0x13` — 0..7 pixlar!) och 16-färgers EGA-palett + overscan/border-färg.
   - **VBlank / Status Register (`0x3DA`):** Bit 0 (display enable) och Bit 3 (vertical retrace) — Keen 4 synkar sin 70 Hz-spelloop mot `0x3DA`!
   - Renderar `320×200` (4:3, korrekt pixel-aspekt → 4:3 på 1080p) till en `uint32_t` RGBA-framebuffer.
2. **Timer & Avbrott (`runtime/hw_pit_kbd.c`):**
   - Keen 4 installerar egna ISR:er på `INT 08h` (PIT kanal 0 omprogrammerad till ~140 Hz / 560 Hz för musik + spelloop) och `INT 09h` (tangentbords-scancodes).
   - Kör `INT 08h`-handlern från huvudloopen i takt med 70/140/560 Hz (eller exakt PIT-divider) så spelets fysik, animationer och IMF-musik går i **exakt** rätt hastighet utan busy-wait-spinn.
3. **Ljud (`runtime/hw_audio.c`):**
   - Integrera en enkel, licensren OPL2/YM3812-emulering (t.ex. `nukedopl` eller `dbopl`/MIT-OPL2) på port `0x388/0x389` för **AdLib-musik (IMF) och AdLib-ljudeffekter** (låt `CONFIG.CK4` / default välja AdLib!).
   - Lägg även till enkel fyrkantsvåg för **PC Speaker** (port `0x61` + PIT kanal 2 `0x42`) som fallback.
   - Mixa ut till **48 000 Hz stereo S16** (matchar PS4 `SceAudioOut` rakt av utan omsampling!).

### Fas 4: Linux-verifiering först (snabb iteration)
1. Bygg med CMake + Ninja (`build/`) mot SDL2.
2. Stöd `--headless --frames N --screenshot out.ppm` för automatisk regressionstestning.
3. **Acceptanskriterier på Linux innan PS4-bygge:**
   - Star Wars-introtexten skrollar mjukt.
   - Huvudmenyn och *Terminator*-/titelskärmen visas med korrekt EGA-palett och skarp grafik.
   - Världskartan (Shadowlands) och första banan (*Border Village*) laddar, skrollar mjukt i 60/70 Hz utan tearing eller felaktiga tiles (bevisar att EGA-latches + pel panning funkar!).
   - Hoppa, pogo-pinne, skjut (Neural Stunner), spara/ladda spel (`SAVEGAM*.CK4`), samt AdLib-musik + SFX fungerar helt rent.

### Fas 5: PS4-port (OpenOrbis)
1. **Referensprojekt på samma disk:**
   - [SC_2_PS4](file:///run/media/nichlas/Liteon500MB/SC_2_PS4) (OpenOrbis CMake, `SceVideoOut` 1080p 4:3 pillarbox, `SceAudioOut` 48 kHz, `ScePad`, `package-ps4.py` med `PkgTool.Core pkg_validate`).
   - [Jazz_Jackrabbit_PS4](file:///run/media/nichlas/Liteon500MB/Jazz_Jackrabbit_PS4) (EutherPort + `OrbisRecompProvisioner` + `fflate`).
2. **PS4-kontroller (DualShock 4 → DOS scancodes):**

   | Funktion | DualShock 4 | DOS-tangent |
   | --- | --- | --- |
   | Gå / sikta upp-ner | D-pad eller Vänster spak | Piltangenter |
   | Hoppa | **Kryss (×)** | `Ctrl` |
   | Pogo-pinne | **Cirkel (○)** | `Alt` |
   | Skjut (Neural Stunner) | **Fyrkant (□)** | `Space` |
   | Statusskärm (score/ammo) | **Triangel (△)** | `Enter` |
   | Huvudmeny / Tillbaka | **Options** | `Esc` |
   | Snabbspara / F-tangenter | **L1 / R1** | `F2` / `F3` (eller `Y`/`N` vid dialoger) |

3. **PS4-videoutgång:**
   - 1080p trippelbuffrad `SceVideoOut` (`WB_ONION` DirectMemory), integer/crisp 4:3-skalning (`1440×1080` centrerat med svarta kanter, eller helskärms-toggle på **L3**).
   - 320×200 → 1440×1080 LUT-blit på PS4 Jaguar tar <1 ms/frame → **klippfast 60/70 FPS**!
4. **PS4-ljud:**
   - 48 kHz stereo `SceAudioOut` på egen `scePthread`-tråd matad från OPL2/PC Speaker-ringbuffert.

### Fas 6: EutherPort-utgåva (`OrbisRecompProvisioner` + `fflate`)
Följ exakt mönstret i [Jazz_Jackrabbit_PS4](file:///run/media/nichlas/Liteon500MB/Jazz_Jackrabbit_PS4/README.md):
1. **Två separata Title IDs** (strikt format `[A-Z]{4}[0-9]{5}`!):
   - Standard/FTP-utgåva: `CKEN01991` (`CONTENT_ID=IV0000-CKEN01991_00-COMMANDERKEEN4PS`) — läser data från `/data/CKeen4/`.
   - **EutherPort-utgåva:** `CKEP01991` (`CONTENT_ID=IV0000-CKEP01991_00-CKEEN4EUTHERPORT`) — läser data från `/data/CKeen4/EutherPort/`. Båda kan installeras sida vid sida på PS4!
2. **Integrera `OrbisRecompProvisioner`** (pinned revision från `NichlasEk/OrbisRecompProvisioner`, se `Jazz_Jackrabbit_PS4` CMake/package-skript) med inbäddad `fflate 0.8.2` (kom ihåg att inkludera `fflate-LICENSE`!):
   - Vid första start när `/data/CKeen4/EutherPort/EGAGRAPH.CK4` (och `GAMEMAPS.CK4`, `AUDIO.CK4`) saknas startar provisionern en lokal webbserver + visar **QR-kod och lokal IP-adress på TV:n**.
   - Spelaren laddar upp sin egen DOS-mapp (`CKeen4/`) eller en ZIP-fil (≤128 MiB, case-insensitive matchning + stöd för wrapper-mapp) från mobil eller dator på samma nätverk.
   - Validera att obligatoriska filer (`EGAGRAPH.CK4`, `GAMEMAPS.CK4`, `AUDIO.CK4`) finns på plats (valfritt även kontroll av `KEEN4E.EXE` om man vill verifiera originalutgåvan) och starta därefter spelet automatiskt!
   - Vid efterföljande starter hittas filerna i `/data/CKeen4/EutherPort/` och spelet bootar direkt utan väntan.
   - Spara `CONFIG.CK4` och `SAVEGAM*.CK4` skrivbart i samma datakatalog (`/data/CKeen4/EutherPort/`).
3. **Byggskript & paketering:**
   - `tools/package-ps4.py` (stöd både standard och `--eutherport`), med egna `assets/icon0.png` (512×512 PNG24) och `assets/pic1.png` (1920×1080 PNG24, <2 MB).
   - Validera alltid med `PkgTool.Core pkg_validate` (29/29 `[OK]`).
   - Skapa en tydlig `README.md` med både **Install with EutherPort (folder or ZIP)** och **Install with FTP**, kontrolltabell och licensnotiser (inga speldata i repot eller publika releases!).

---

## 4. Viktiga OpenOrbis / PS4-fallgropar att undvika (lärdomar från `SC_2_PS4` & `SC2_2_PS4`)

1. **`TITLE_ID`-format:** Måste strikt matcha `[A-Z]{4}[0-9]{5}` (4 bokstäver + 5 siffror, t.ex. `CKEN01991` / `CKEP01991`). Siffror i de första 4 tecknen får GoldHEN Package Installer att vägra installera.
2. **OpenOrbis `pthread` & `stat` ABI-mismatch (musl vs FreeBSD `libkernel.sprx`):**
   - Använd **`scePthreadMutexInit` / `scePthreadMutexLock`** (från `<orbis/libkernel.h>`) i PS4-kod istället för `PTHREAD_MUTEX_INITIALIZER` (som är `NULL` på PS4) eller `pthread_mutexattr_t` (4 byte i musl-headers vs 8 byte i `libkernel.sprx`!).
   - Använd **`lseek(fd, 0, SEEK_END)`** eller `fseek/ftell` istället för `stat().st_size` (offset för `st_size` skiljer sig mellan musl `struct stat` och PS4 FreeBSD `OrbisKernelStat`).
3. **DirectMemory-typ:** Använd alltid `ORBIS_KERNEL_WB_ONION` (cachad, snabb CPU) för arbetsminne/arenor, aldrig ocachad `WC_GARLIC` för CPU-läsningar.
4. **Kompilatorflaggor:**
   - `-march=btver2` (AMD Jaguar, PS4:ans exakta CPU).
   - `-O2` på runtime/EGA/OPL2. Om multitrådade spinloops används i lyft kod, håll dem säkra med `volatile` eller `-O1`.
   - `llvm-strip --strip-debug` före `create-fself`, och sätt `DOTNET_BUNDLE_EXTRACT_BASE_DIR` i build-mappen när `PkgTool.Core` anropas.
5. **PS4-loggning:** `stderr` från `fprintf` syns inte automatiskt på PS4 — skriv en liten `ps4_trace()` som appendar med rå `open`/`write` till `/data/CKeen4/recomp.log` under felsökning.
6. **PS4-hårdvara för testning:** GoldHEN FTP ligger på `192.168.32.242:2121`, PKG:er laddas upp till `/data/pkg/`.

---

## 5. Leverabler & Definition of Done

- [ ] `tools/unlzexe.py` + `tools/lift_dos16.py` genererar reproducerbar C99-kod från användarens `KEEN4E.EXE`.
- [ ] Linux-bygge (`build/keen4_recomp`) spelbart i 60/70 FPS med komplett EGA-skrollning, AdLib-musik/SFX, spara/ladda och `--headless`-test.
- [ ] PS4 standard-PKG (`CKEN01991`) validerad (29/29 `[OK]`) och verifierad på riktig PS4 (1080p 4:3, DualShock 4, 48 kHz ljud).
- [ ] PS4 **EutherPort**-PKG (`CKEP01991`) med `OrbisRecompProvisioner` + `fflate 0.8.2` validerad och verifierad end-to-end (QR → uppladdning av `CKeen4`-mapp/ZIP → direkt spelstart + fungerande sparningar).
- [ ] Rent git-repo (inga upphovsrättsskyddade `.EXE`/`.CK4`-filer committade), komplett `README.md` och licensfiler.
