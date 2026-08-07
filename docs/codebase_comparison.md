# Codebase Comparison: E1B vs gnsslib vs L1C

## Overview

Comparison of three GNSS receiver codebases at the source level:

| Property | **E1B** (`libgnss-recv-e1b/source/`) | **gnsslib** (`erlangnetwork-gnsslib-master/src/core/`) | **L1C** (`libgnss-recv-l1c/source/`) |
|---|---|---|---|
| Signal | Galileo E1-B (I/NAV, 4ms code) | GPS L1C/A, GLONASS, BeiDou, Galileo E1, SBAS | GPS L1C (CNAV-2, 10ms code, BOC) |
| Source files | **9** (4 top + 2 mac + 3 phy) | **23** (9 top + 6 mac + 8 phy) | **4** (2 top + 0 mac + 2 phy) |
| Total source size | ~51 KB | ~207 KB | ~11 KB |
| Architecture | Clean 3-layer (PHY/MAC/APP) | Monolithic multi-GNSS | Skeleton 3-layer (MAC empty) |
| Libraries used | `libgnss-ephemeris`, `libgnss-codes`, `libgnss-coding`, PFFFT | Self-contained, PFFFT, LAPACK | `libgnss-ephemeris`, PFFFT, OpenSSL |
| Modular? | ✅ Signal-specific, factored | ❌ Tightly coupled | ✅ Signal-specific, very early stage |

---

## Architecture Diagram

```mermaid
graph TB
    subgraph "E1B Receiver (9 files, 51 KB)"
        direction TB
        E_APP["APP Layer"]
        E_MAC["MAC Layer"]
        E_PHY["PHY Layer"]
        E_APP --> E_MAC --> E_PHY
        
        E_CH["channel.c<br/>State machine"]
        E_RX["receiver.c<br/>Multi-channel loop"]
        E_REC["recording.c<br/>IQ file I/O"]
        E_DSP["dsp.c<br/>Carrier gen/mix"]
        
        E_INAV["inav.c<br/>I/NAV FEC+CRC+decode"]
        E_EPH["ephemeris.c<br/>Init/validity"]
        
        E_ACQ["acquisition.c<br/>FFT cold/warm acq"]
        E_SIG["signal.c<br/>Code gen (libgnss-codes)"]
        E_TRK["tracking.c<br/>PLL/DLL E/P/L"]
        
        E_APP --- E_CH & E_RX & E_REC & E_DSP
        E_MAC --- E_INAV & E_EPH
        E_PHY --- E_ACQ & E_SIG & E_TRK
    end
    
    subgraph "gnsslib Reference (23 files, 207 KB)"
        direction TB
        G_APP["APP Layer"]
        G_MAC["MAC Layer"]
        G_PHY["PHY Layer"]
        G_APP --> G_MAC --> G_PHY
        
        G_INIT["sdrinit.c<br/>Config + multi-GNSS init"]
        G_RCV["sdrrcv.c<br/>Main receiver loop"]
        G_CMN["sdrcmn.c<br/>FFT/resample/mixing"]
        G_OUT["sdrout.c<br/>NMEA/RINEX output"]
        G_SYNC["sdrsync.c<br/>Thread sync"]
        G_SM["statemachine.c<br/>Channel FSM"]
        G_PVT["positioning_engine.c<br/>PVT (LS solver)"]
        G_PVTI["pos_engine_init.c<br/>PVT init"]
        G_PR["pseudorange.c<br/>PR computation"]
        
        G_NAV["navigation.c<br/>Frame sync/dispatch"]
        G_GAL["sdrnav_gal.c<br/>Galileo I/NAV"]
        G_BDS["sdrnav_bds.c<br/>BeiDou D1/D2"]
        G_GLO["sdrnav_glo.c<br/>GLONASS"]
        G_SBS["sdrnav_sbs.c<br/>SBAS"]
        G_GPS["subframe_l1ca.c<br/>GPS LNAV"]
        
        G_ACQ1["acquisition.c"]
        G_ACQ2["acquisition_20ms.c"]
        G_ACQI["acq_initialization.c"]
        G_ACQF["acquisition_pffft.c"]
        G_ACQS["sdracq.c"]
        G_TRKI["sdrtrk.c"]
        G_TRK["tracking.c"]
        G_MIX["tracking_getmixedbuff.c"]
        
        G_APP --- G_INIT & G_RCV & G_CMN & G_OUT & G_SYNC & G_SM & G_PVT & G_PVTI & G_PR
        G_MAC --- G_NAV & G_GAL & G_BDS & G_GLO & G_SBS & G_GPS
        G_PHY --- G_ACQ1 & G_ACQ2 & G_ACQI & G_ACQF & G_ACQS & G_TRKI & G_TRK & G_MIX
    end
    
    subgraph "L1C Receiver (4 files, 11 KB)"
        direction TB
        L_APP["APP Layer"]
        L_MAC["MAC Layer (empty)"]
        L_PHY["PHY Layer"]
        L_APP --> L_MAC --> L_PHY
        
        L_CH["l1c_channel.c<br/>State machine"]
        L_IMTD["imtd_crypto.c<br/>SHA-256 + Ed25519"]
        
        L_ACQ["acquisition.c<br/>FFT cold acq"]
        L_TRK["tracking.c<br/>PLL/DLL E/P/L"]
        
        L_APP --- L_CH & L_IMTD
        L_PHY --- L_ACQ & L_TRK
    end
```

---

## Layer-by-Layer File Mapping

### PHY Layer — Signal Processing

| Function | E1B | gnsslib | L1C | Notes |
|---|---|---|---|---|
| **Code generation** | [`signal.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/phy/signal.c) (1.2 KB) | [`acq_initialization.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/phy/acquisition_initialization.c) (12 KB) | *implicit in acq* | E1B delegates to `libgnss-codes`; gnsslib has its own inline generators for all constellations |
| **Carrier gen/mixing** | [`dsp.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/dsp.c) (1.9 KB) | [`sdrcmn.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/sdrcmn.c) (33.7 KB) | *inside tracking.c* | gnsslib bundles FFT, resampling, mixing, etc. in one huge utility file |
| **Acquisition** | [`acquisition.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/phy/acquisition.c) (3.9 KB) | 5 files (12.5 KB total) | [`acquisition.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-l1c/source/phy/acquisition.c) (3.6 KB) | E1B and L1C: single-file FFT acq. gnsslib: split into dispatcher, 20ms, init, FFT, state machine |
| **Tracking** | [`tracking.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/phy/tracking.c) (10.5 KB) | 3 files (20.5 KB total) | [`tracking.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-l1c/source/phy/tracking.c) (2.3 KB) | All three: PLL/DLL with E/P/L correlators. gnsslib adds FLL and carrier wipeoff buffer |

**Key observations:**
- E1B and L1C acquisition/tracking are **structurally identical** (same pattern: `init` + `step`/`update`)
- gnsslib's PHY is **monolithic**: the 33 KB `sdrcmn.c` alone is larger than the entire L1C codebase
- gnsslib acquisition is split across 5 files; E1B/L1C each fit in one file
- L1C tracking is very minimal (2.3 KB) — likely needs expansion

---

### MAC Layer — Message Decode

| Function | E1B | gnsslib | L1C | Notes |
|---|---|---|---|---|
| **Nav message decoder** | [`inav.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/mac/inav.c) (12 KB) | [`sdrnav_gal.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/mac/sdrnav_gal.c) (11 KB) | *(empty — declared in `l1c_cnav2.h` only)* | E1B has FEC+CRC+interleaver+streaming; gnsslib has inline decode; L1C MAC not yet implemented |
| **Eph decode** | delegates to `galileo_inav_sbf2eph()` in lib | inline in `gal_decode_word()` | — | E1B now uses the shared library; gnsslib has its own copy |
| **Frame sync** | inside `inav.c` (`push_symbol`, `match_preamble`) | [`navigation.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/mac/navigation.c) (18 KB) | — | gnsslib has a generic frame-sync dispatcher for all constellations |
| **Eph init/validity** | [`ephemeris.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/mac/ephemeris.c) (1 KB) | inside constellation decoders | — | E1B has clean separation |
| **Other constellations** | — | GPS, BeiDou, GLONASS, SBAS (4 files, 34 KB) | — | gnsslib supports 5 constellations |

**Key observations:**
- E1B's `inav.c` is a **complete I/NAV pipeline** (FEC → interleave → CRC → page assembly → ephemeris) — gnsslib's `sdrnav_gal.c` does roughly the same work but is more tightly coupled to the gnsslib channel struct
- L1C has **no MAC implementation yet** — `l1c_cnav2.h` declares the CNAV-2 decoder API but `source/mac/` is empty
- gnsslib's `navigation.c` is a **generic frame-sync dispatcher** that could be useful as a reference for L1C's CNAV-2 frame sync

---

### APP Layer — Receiver Management

| Function | E1B | gnsslib | L1C | Notes |
|---|---|---|---|---|
| **Channel state machine** | [`channel.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/channel.c) (6 KB) | [`statemachine.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/statemachine.c) (9 KB) | [`l1c_channel.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-l1c/source/l1c_channel.c) (2.7 KB) | All three: ACQ→TRK FSM. E1B and L1C very similar structure |
| **Receiver loop** | [`receiver.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/receiver.c) (6.9 KB) | [`sdrrcv.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/sdrrcv.c) (16.8 KB) | — | L1C has no top-level receiver yet |
| **IQ recording** | [`recording.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/recording.c) (6.5 KB) | — | — | E1B-only feature |
| **PVT** | — (uses external lib) | [`positioning_engine.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/positioning_engine.c) + `_init.c` (49 KB) | — | gnsslib has full inline PVT with LS solver |
| **Pseudoranges** | — | [`pseudorange_computation.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/pseudorange_computation.c) (7.5 KB) | — | gnsslib-only |
| **Output** | — | [`sdrout.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/sdrout.c) (13.7 KB) | — | NMEA/RINEX output, gnsslib only |
| **Init/Config** | — | [`sdrinit.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/sdrinit.c) (30.8 KB) | — | gnsslib's largest file — multi-GNSS config |
| **Thread sync** | — | [`sdrsync.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/sdrsync.c) (6.3 KB) | — | gnsslib-only |
| **DSP utilities** | [`dsp.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/dsp.c) (1.9 KB) | [`sdrcmn.c`](file:///home/shu/Documents/GNSS-Receiver/erlangnetwork-gnsslib-master/src/core/sdrcmn.c) (33.7 KB) | — | gnsslib bundles everything in one huge file |
| **Crypto/Auth** | — | — | [`imtd_crypto.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-l1c/source/imtd_crypto.c) (2 KB) | L1C-only: SHA-256 + Ed25519 for IMTD |

---

## Functional Comparison: Key Equivalences

### Galileo E1-B Decoder: E1B `inav.c` vs gnsslib `sdrnav_gal.c`

| Aspect | E1B `inav.c` | gnsslib `sdrnav_gal.c` |
|---|---|---|
| FEC decode | Viterbi K=7 r=1/2 (via `libgnss-coding`) | Inline Viterbi |
| Interleaver | 30×8 block (`e1b_inav_interleave/deinterleave`) | Inline 30×8 |
| CRC | Bit-serial CRC-24Q (custom) | Inline CRC-24Q |
| Page assembly | even/odd page-part assembly | Same logic |
| Ephemeris decode | Delegates to `galileo_inav_sbf2eph()` (library) | Inline `gal_decode_word()` |
| Frame sync | Preamble match with polarity/half-rate resolution | Preamble match |
| Streaming API | `e1b_inav_feed()` — one symbol at a time | `sdrnav_process()` — batch of I/Q |
| Encoder (test) | `e1b_inav_encode_word/page()` | — |

### Acquisition: E1B vs gnsslib vs L1C

| Aspect | E1B | gnsslib | L1C |
|---|---|---|---|
| Algorithm | FFT-based circular correlation | FFT-based (PFFFT) | FFT-based circular correlation |
| Doppler search | Grid search over configurable range | Grid search | Grid search |
| Code replica | Pre-FFT'd (`libgnss-codes`) | Pre-FFT'd (inline) | Pre-FFT'd |
| API | `acq_init()/acq_step()` | `sdracq_do()` | `acq_init()/acq_step()` |

### Tracking: E1B vs gnsslib vs L1C

| Aspect | E1B | gnsslib | L1C |
|---|---|---|---|
| Correlators | E/P/L (3-tap) | E/P/L (3-tap) | E/P/L (3-tap) |
| Carrier loop | PLL (Costas) | PLL + FLL | PLL (Costas) |
| Code loop | DLL (E-L power) | DLL (E-L) | DLL (E-L power) |
| Integration | Coherent (4ms for E1B) | Coherent (1/4/10/20ms) | Coherent (10ms for L1C) |
| Lock detection | CN0-based | CN0 + lock indicators | CN0-based |
| API | `trk_init()/trk_update()` | `sdrtrk_update()` | `trk_init()/trk_update()` |

---

## Code Sharing Opportunities

### Already Shared (via libraries)

| Component | Library | Used by |
|---|---|---|
| Ephemeris decode/encode | `libgnss-ephemeris` | E1B ✅, L1C (potential) |
| Ranging codes | `libgnss-codes` | E1B ✅ |
| Viterbi + CRC | `libgnss-coding` | E1B ✅ |
| Date/time | `libgnss-util` | E1B ✅, L1C (potential) |

### Potential Sharing (E1B ↔ L1C)

> [!IMPORTANT]
> The E1B and L1C receivers share nearly identical PHY-layer patterns (acquisition and tracking). The following could be factored into shared code or templates:

| Component | E1B file | L1C file | Shared potential |
|---|---|---|---|
| Acquisition engine | `phy/acquisition.c` (3.9 KB) | `phy/acquisition.c` (3.6 KB) | **High** — same FFT-based algorithm, different code length/rate |
| Tracking engine | `phy/tracking.c` (10.5 KB) | `phy/tracking.c` (2.3 KB) | **High** — same PLL/DLL structure, different integration times |
| Channel state machine | `channel.c` (6 KB) | `l1c_channel.c` (2.7 KB) | **High** — identical ACQ→TRK FSM |
| DSP utilities | `dsp.c` (1.9 KB) | *none* | **Medium** — carrier gen/mix is signal-independent |
| Receiver loop | `receiver.c` (6.9 KB) | *none* | **Medium** — L1C will need one |
| Recording I/O | `recording.c` (6.5 KB) | *none* | **Low** — E1B-specific format, could be generalized |

### What gnsslib Has That E1B/L1C Don't

| gnsslib component | Size | Useful for E1B/L1C? |
|---|---|---|
| `positioning_engine.c` + `_init.c` | 49 KB | ✅ Full PVT solver — E1B currently external |
| `pseudorange_computation.c` | 7.5 KB | ✅ Pseudorange computation |
| `sdrout.c` (NMEA/RINEX) | 13.7 KB | ✅ Output formatting |
| `sdrnav_gal.c` (Galileo decoder) | 11 KB | Already superseded by E1B's `inav.c` + library |
| `navigation.c` (frame sync) | 18 KB | Reference for L1C CNAV-2 frame sync |
| Multi-constellation MAC decoders | 34 KB | Not needed for signal-specific receivers |

### What L1C Has That Others Don't

| L1C component | Size | Notes |
|---|---|---|
| `imtd_crypto.c` (SHA-256, Ed25519) | 2 KB | L1C authentication — unique to L1C, may be needed for Galileo OSNMA later |

---

## Summary

```mermaid
graph LR
    subgraph "Maturity"
        E1B["E1B: Complete<br/>PHY + MAC + APP"]
        GN["gnsslib: Reference<br/>Multi-GNSS monolith"]
        L1C["L1C: Skeleton<br/>PHY only, MAC empty"]
    end
    
    GN -->|"ported Galileo decoder to"| E1B
    E1B -->|"template for"| L1C
```

| Aspect | Winner | Why |
|---|---|---|
| **Modularity** | E1B | Clean 3-layer arch, library dependencies, single-signal focus |
| **Completeness** | gnsslib | Full PVT, multi-GNSS, NMEA/RINEX output |
| **Code quality** | E1B | Factored, unit-tested, uses shared libraries |
| **Features** | gnsslib | 5 constellations, positioning, output formats |
| **L1C readiness** | Low | MAC layer empty, no receiver loop, minimal tracking |
| **Authentication** | L1C | IMTD crypto support (Ed25519/SHA-256) |

## Open Questions

> [!IMPORTANT]
> **Q1:** What is the intended next step? Is this comparison for:
> - **(A)** Porting gnsslib components (e.g. PVT, CNAV-2 frame sync) into the E1B/L1C architecture?
> - **(B)** Building the L1C MAC layer (CNAV-2 decoder) using E1B's `inav.c` as a pattern?
> - **(C)** Factoring shared PHY code between E1B and L1C into a common library?
> - **(D)** Something else?

> [!IMPORTANT]
> **Q2:** The gnsslib `sdrnav_gal.c` has its own inline Galileo I/NAV ephemeris decoder — should it be updated to call `galileo_inav_sbf2eph()` from `libgnss-ephemeris` (like E1B now does), or is that codebase considered legacy/reference-only?
