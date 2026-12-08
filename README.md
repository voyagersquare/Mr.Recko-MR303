# Mr.Recko MR-303 — BOSS SP-303 Dr. Sample Emulator (Windows 11 Standalone)

**Mr.Recko MR-303** je vjerna, hardverski točna **Windows 11 standalone** emulacija legendarnog **BOSS / Roland SP-303 Dr. Sample** phrase samplera, s 1:1 3D fotorealističnim korisničkim sučeljem modeliranim i renderiranim u **Blenderu 4.0.2 (Cycles)** te autentičnim C++20 DSP engineom izrađenim prema službenom *BOSS SP-303 Owner's Manual* i *TurboStart* priručniku.

![Mr.Recko MR-303 Preview](assets/sp303_match_preview.png)

---

## Značajke / Features

### 1. 1:1 3D Fotorealistično Sučelje (Blender 4.0.2 Cycles)
- Modelirano u mjerilu stvarnog uređaja (`170 × 241 × 67 mm`) u `blender/render_sp303.py` i `blender/generate_textures.py`:
  - Tamno-grafitno lijevano ABS kućište s utisnutim oznakama (`IN — LINE — OUT`, `MIDI IN`, `POWER ON`, `DC IN`, `PHONES`, `MEMORY CARD`, `MIC LEVEL`, `MIC`), gornjim kromiranim RCA konektorima, poklopcem za SmartMedia karticu i donjim `MIC LEVEL` kotačićem.
  - Brušena aluminijska prednja ploča s autentičnim sitotiskom (`BOSS`, `Dr. Sample`, `SP-303`, `EFFECTS CONTROL`, 1–21 MFX tablica, crvena `PATTERN SEQUENCER` traka, `SAMPLE MODE` i `SAMPLING` okviri).
  - 65-frame 3D rotirajući BOSS potenciometri (`VOLUME`, `CTRL 1`, `CTRL 2`, `CTRL 3/MFX`) renderirani u Cyclesu s realnim sjenama i odsjajima.
  - Fizički osvijetljeni mliječno-prozirni silikonski gumeni padovi (`1`–`8`, `HOLD`, `EXT SOURCE`) i sve 23 funkcijske/FX/bank tipke iz zasebnog Cycles emission prolaza.
  - 3-znamenkasti kosi crveni 7-segmentni LED zaslon (`BPM/VALUE`) sa svim originalnim SP-303 porukama i treperećim točkama (`303`, `Ptn`, `Prt`, `dEL`, `dAL`, `trC`, `CHG`, `EMP`, `FuL`, `FMt`, `rdY`, `rEC`, `ErS`, `Edt`, `LEV`, `ini`, `UAU`, `AiF`, `S.SV`, `S.Ld`, `P.SV`, `P.Ld`, `Aut`, `tMP`, `oFF`, `-4`..`-1`, `-0-`..`-8-`, `P01`–`P16`, `t32`–`t1`, `-C`–`CC`).

### 2. Točan SP-303 DSP & Hardverska Arhitektura
- **8-glasna polifonija** (8 mono / 4 stereo glasa u normalnom radu; **4 mono / 2 stereo glasa tijekom Resamplinga**) s *last-note priority* krađom najstarijeg glasa.
- **Tri originalne kvalitete sampliranja**:
  - `STANDARD` — 44.1 kHz
  - `LONG` — 22.05 kHz (2× dulje vrijeme)
  - `LO-FI` — 11.025 kHz (6× dulje vrijeme + autentičan 303 lo-fi karakter)
- **Svih 26 ugrađenih efekata** (jedan aktivan efekt u trenutku, baš kao na hardveru — za slaganje više efekata koristi se digitalni `RE-SAMPLE`!):
  - **5 direktnih efekata**: `FILTER + DRIVE`, `PITCH`, `DELAY` (13 točnih notnih podjela `t32`–`t1` sinkroniziranih na BPM, max 1450 ms), legendarni **`VINYL SIM`** (pumpajući bus kompresor + toplina gramofona + šum/pucketanje ploče + 33⅓ RPM Wow & Flutter), te DJ 3-pojasni full-kill **`ISOLATOR`**.
  - **21 MFX efekt** (`Hold [MFX] + CTRL 3/MFX`): `1 REVERB`, `2 TAPE ECHO`, `3 CHORUS`, `4 FLANGER` (s Manual modom na RATE=0), `5 PHASER` (s Manual modom na RATE=0), `6 TREMOLO/PAN`, `7 DISTORTION`, `8 OVERDRIVE`, `9 FUZZ`, `10 WAH`, `11 OCTAVE`, `12 COMP`, `13 EQUALIZER`, `14 LO-FI`, `15 NOISE GEN`, `16 RADIO TUNING`, `17 SLICER` (svih 16 točnih ritamskih obrazaca `P01`–`P16` s p. 26 priručnika + ugrađeni flanger), `18 RING MOD`, `19 CHROMATIC PS` (2-glasni ±12 polutonova), `20 VOICE TRANS.`, `21 C.CANCELER`.
- **Per-Pad FX Routing & Effect Grab**:
  - `REMAIN + Pad`: pojedinačno uključivanje/isključivanje efekta po padu (uz dugo/kratko treperenje trenutnog pada).
  - `REMAIN + FX tipka`: primjena efekta na **svih 32 pada** istovremeno (FX tipka treperi).
  - `TAP TEMPO + FX tipka`: trenutni **Effect Grab** dok god držiš tipku.
- **Potpuni Sample Edit & Resampling**:
  - `GATE` / `TRIGGER`, `LOOP` / `ONE-SHOT`, `REVERSE`, `HOLD`, `EXT SOURCE` (uživo kroz WASAPI Line/Mic ulaz!).
  - `MARK` (označavanje Start/End točke u letu + BPM snap), fino podešavanje `START/END/LEVEL` (±130 ms, min 100 ms razmak, razina 0–127), `TRUNCATE` (`DEL` → `MARK` → `DEL`), `TIME/BPM` s real-time **Time Modify** (0.5×–1.3× bez promjene visine tona, `oFF` / `40–200` / `Ptn`), `DEL`, `DEL ALL` (`CANCEL + DEL`), `EXCHANGE` (`DEL + REC`).
  - `REC` (ručno sampliranje + **Auto Sampling** prag `-0-`..`-8-` preko `CANCEL + REC`) i digitalni `RE-SAMPLE`.
- **96 PPQN Pattern Sequencer**:
  - 4 banke × 8 patterna (A/B interna + C/D SmartMedia), 1–99 taktova, ~7.500 nota, BPM 40–200 (s originalnim SP-303 koracima i 4-tap `TAP TEMPO`).
  - Snimanje u petlji (Loop Recording & Overdubbing) s 1-taktnim odbrojavanjem (`-4, -3, -2, -1`) i metronomom, Quantize (`oFF`, `4`, `8`, `8-3`, `16`), brisanje grešaka u stvarnom vremenu (`DEL` → `ErS`).
- **Tvornička Banka A + Demo Pattern A1**:
  - Odmah pri prvom pokretanju Banka A (Padovi 1–8) sadrži 8 spremnih boom-bap/groove samplova, a Pattern Banka A Pad 1 sadrži gotov demo ritam (92 BPM) — pritisni `PATTERN SELECT` → `Pad 1`!
- **Tamni `File | View | Help` gornji izbornik i prozor `Audio / MIDI Settings` (`Ctrl+,`)**:
  - Čisti tamni gornji izbornik (`File`, `View`, `Help`) i zasebni tamni **`Audio / MIDI Settings`** prozor u profesionalnom DAW stilu:
    - `Audio device type` (`Windows Audio (WASAPI)` ili `ASIO`) i `Device` (svi instalirani 64-bit ASIO driveri: ASIO4ALL, UMC ASIO, Akai MPC ASIO, Focusrite, Steinberg, Realtek, itd. + `<< none >>`) uz **`Test`** gumb (440 Hz test ton).
    - `Active output channels` i `Active input channels` s odabirom stereo parova (`Out 1 + 2`, `Out 3 + 4`, `In 1 + 2`, `In 3 + 4`) te opcijom **`PC System Audio (WASAPI Loopback)`** za snimanje zvuka s računala (YouTube, Spotify, browser, DAW) izravno na bilo koji pad!
    - `Sample rate`, `Audio buffer size` (uz prikaz latencije u ms), **`Control Panel`** (izravno otvara nativni ASIO Control Panel) i **`Reset Device`**.
    - `Active MIDI inputs` popis svih spojenih MIDI kontrolera s pojedinačnim kvačicama, plus `MIDI Controller Preset` (Akai MPD/MPC/MPK, Roland SP-404, Novation, NI Maschine, Arturia, Korg, SP-303, Universal Omni), `MIDI Channel`, `MIDI Sync` i **`MIDI Learn`**.
  - **256-Step Song Arranger (`Ctrl+G`)**: `File → Song Arranger (256 Steps — Play / WAV / MP3)...` otvara prošireni SP-303 aranžer u stilu samog uređaja s **256 koraka** (`16 × 16` mreža): odaberi pattern (`P1`–`P32`), lijevim klikom/povlačenjem slaži korake, **desnim klikom briši korak**, pokreni/zaustavi jednim gumbom **`PLAY / STOP`** (ili `Space`) uz live igranje efektima, te izvezi cijelu pjesmu offline u **`WAV`** (16-bit 44.1 kHz stereo) ili ugrađeni **`MP3`** (320 kbps stereo, bez vanjskih DLL-ova).
  - **Snimanje Master izlaza u WAV (`Ctrl+R`)**: `File → Record Master Output to WAV...` snima cijeli tvoj beat/jam u stereo 16-bit 44.1 kHz `.WAV`.
- **Puni zaslon bez izobličenja (`F11`)**:
  - Visoka nativna rezolucija (`1000 × 1440`) s autentičnim vintage maslinasto-bež gumenim padovima/tipkama i crnim 3D BOSS potenciometrima, uz očuvanje 1:1 omjera stranica u svim veličinama prozora (`View`) i `F11` punom zaslonu.
- **Virtualna 64 MB SmartMedia kartica**:
  - Banke C/D, 7 Backup slotova (`CANCEL + BANK C/D` za Save `S.SV`/`P.SV`, `CANCEL + BANK A/B` za Load `S.Ld`/`P.Ld`), Format (`CANCEL + REMAIN`), Write-Protect (`Prt`), te uvoz `SMPL0001.WAV`–`SMPL0008.WAV`/`.AIF` iz mape `smartmedia/`.
  - Drag & Drop `.wav` / `.aif` / `.mp3` / `.flac` datoteka izravno na bilo koji pad + izvoz pada u `.WAV` (cijeli ili odrezani Start/End)!

---

## Pokretanje na Windows 11

Gotova samostalna **64-bitna Windows 11 izvršna datoteka** (bez vanjskih DLL ovisnosti, sa svim Blender grafikama ugrađenim u `.exe`) nalazi se u:

```text
dist/MrRecko-MR303.exe
```

Samo preuzmi i pokreni `MrRecko-MR303.exe`!

### Kontrole mišem i tipkovnicom
- **Lijevi klik (i držanje)**: Padovi i tipke (radi autentičan `GATE`, `HOLD`, `EFFECT GRAB`).
- **Desni klik na modifikatorsku tipku** (`MFX`, `REMAIN`, `CANCEL`, `DEL`, `MARK`, `TAP TEMPO`, `HOLD`): **zaključava držanje (latch)** kako bi s jednim mišem bez napora izvodio sve dvostruke SP-303 kombinacije (npr. desni klik na `MFX` + okreni `CTRL 3/MFX` za odabir MFX 1–21!).
- **Desni klik na Pad 1–8**: izbornik za učitavanje audio datoteke, izvoz u WAV (cijeli ili odrezani), ili brisanje pada.
- **Povlačenje mišem gore/dolje ili kotačić miša (Mouse Wheel)** na potenciometrima (`VOLUME`, `CTRL 1–3`): glatko okretanje; **dvoklik** vraća potenciometar točno na 12 sati.
- **Drag & Drop**: povuci `.wav`, `.aif`, `.mp3` ili `.flac` iz Windows Explorera izravno na željeni pad!
- **Tipkovnica**:
  - `1`–`8` (ili `Q,W,A,S,Z,X,C,V` / Numpad `1`–`8`): Padovi 1–8
  - `Space`: `HOLD` | `E`: `EXT SOURCE` | `F1`–`F4`: Banke A–D
  - `P`: `PATTERN SELECT` | `Esc` / `Backspace`: `CANCEL` (Pattern Stop)
  - `Tab`: `REMAIN` | `T`: `TAP TEMPO` / `EFFECT GRAB` | `M`: `MARK`
  - `F` (`FILTER+DRIVE`), `G` (`VINYL SIM`), `H` (`ISOLATOR`), `J` (`MFX`)

---

## Izgradnja iz izvornog koda (Build)

### 1. Ponovno generiranje 3D UI grafika u Blenderu (opcionalno)
```bash
python3 blender/generate_textures.py
blender --background --python blender/render_sp303.py -- all
```

### 2. Build na Windows 11 (Visual Studio / MSVC)
```powershell
cmake -B build -A x64
cmake --build build --config Release
.\build\Release\mr303_tests.exe
.\build\Release\MrRecko-MR303.exe
```

### 3. Cross-compile za Windows 11 na Linuxu (MinGW-w64)
```bash
cmake -B build-win -G Ninja -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-win
```