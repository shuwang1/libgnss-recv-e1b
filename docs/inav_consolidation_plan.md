## Goal Description
The objective is to consolidate the Galileo I/NAV ephemeris decoding logic, which is currently duplicated and split between `source/mac/inav.c` and `lib/libgnss-ephemeris/source/inav_ephemeris.c`. 

My analysis of the two files revealed:
- `source/mac/inav.c` contains the active, working streaming I/NAV decoder used by the receiver. However, it violates architectural boundaries by containing the raw ephemeris bit-parsing logic (extracting satellite orbit parameters), which properly belongs in `libgnss-ephemeris`.
- `lib/libgnss-ephemeris/source/inav_ephemeris.c` is a legacy, batch-based port that is entirely unused. It contains dangling references to non-existent functions (`e1c_bits_to_uint`, `e1c_twos_comp` from an E1-C project), and it only survives the build process because it is archived in a static library and its functions are never linked/called.

The proposed change will move the functional word-parsing logic from the MAC layer into the Ephemeris library, replacing and deleting the broken legacy code.

## User Review Required
> [!WARNING]
> This plan proposes **deleting** the legacy `decode_inav_ephemeris` batch function entirely, as it contains unresolved external dependencies and is currently dead code. If there is a reason to keep a batch-decoding API, we can adapt the working streaming logic into a new batch wrapper, but I propose removing the broken batch code to clean up the repository.

## Open Questions
- Are there any downstream tools, MATLAB scripts, or tests outside of this repository that expect the `decode_inav_ephemeris` function to exist with its current signature?

## Proposed Changes

### `lib/libgnss-ephemeris`
Moves the working ephemeris decoding logic here and removes the dead code.
#### [DELETE] `source/inav_ephemeris.c`
- This file contains the broken legacy batch decoder and dangling externs. Delete it completely.

#### [NEW] `source/inav2ephemeris.c`
- Create this new file to host `e1b_inav_decode_ephemeris_word` and `e1b_inav_encode_word`, mirroring the structure of `beidou_cnav2ephemeris.c` and `beidou_lnav2ephemeris.c`.
- Move the bit manipulation helpers (`ubits`, `sbits`, `reverse8`, etc.) needed for ephemeris decoding here.

#### [MODIFY] `inc/ephemeris.h` (or similar header)
- Declare `e1b_inav_decode_ephemeris_word` and `e1b_inav_encode_word` so that the MAC layer can call them.

---

### `source/mac`
Strips ephemeris parsing from the MAC layer so it focuses purely on tracking, framing, FEC, and CRCs.
#### [MODIFY] `source/mac/inav.c`
- Remove `e1b_inav_decode_ephemeris_word`, `e1b_inav_encode_word`, and the bit extraction helpers.
- Add `#include "ephemeris.h"` (or the appropriate header) so it can see the ephemeris decoding declarations.

#### [MODIFY] `include/inav.h`
- Remove declarations for `e1b_inav_decode_ephemeris_word` and `e1b_inav_encode_word` since they will now live in the ephemeris library's headers.

---

### `Build System`
#### [MODIFY] `CMakeLists.txt`
- Replace `lib/libgnss-ephemeris/source/inav_ephemeris.c` with `lib/libgnss-ephemeris/source/inav2ephemeris.c` in the `libgnss-ephemeris` library source list.

## Verification Plan

### Automated Tests
Run the full CMake build and CTest suite to verify that:
1. The linker errors do not return (confirming the headers/symbols match).
2. The unit tests (specifically `test_inav` or `test_ephemeris` if they exist) still pass, ensuring bit-perfect decoding matches the prior implementation.

```bash
cd build/ && rm -rf * && cmake ../ && make && make test
```

### Manual Verification
No manual verification is strictly required if the unit tests pass, but the user can verify that the receiver still correctly decodes I/NAV ephemeris and produces identical log output to before.
