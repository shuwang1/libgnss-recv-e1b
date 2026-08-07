# Replace `e1b_inav_decode_ephemeris_word()` with `galileo_inav_sbf2eph()`

## Goal Description

The receiver's MAC layer ([inav.c](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/mac/inav.c)) contains its own `e1b_inav_decode_ephemeris_word()` that duplicates what `galileo_inav_sbf2eph()` now does in the library. This change replaces the MAC-layer function body with a call to the library version, then removes the now-redundant local copy.

## Key Technical Facts

### Input format difference (critical)

| Layer | Input type | Format |
|-------|-----------|--------|
| Receiver (`e1b_inav_word_t`) | `uint8_t bits[128]` | **1 bit per byte** |
| Library (`galileo_inav_sbf2eph`) | `uint8_t nav[16]` | **8 bits per byte, MSB-first** |

A **pack helper** is required to convert from one-bit-per-byte → packed-bytes before calling the library function.

### Receiver-specific fields not set by the library function

The old `e1b_inav_decode_ephemeris_word()` also writes to `ephem_t` fields that are **receiver-only** (not in the library's `ephem_t` definition as visible from headers, but physically present in the struct at runtime):

| Field | Word | What to do |
|-------|------|------------|
| `e->eph_mask` | 1–5 | Keep setting in `inav.c` **after** the library call |
| `e->iono_storm` | 5 | Keep setting in `inav.c` — from `ion.ai[3]` (already decoded by the library) |
| `e->gal_iono_valid` | 5 | Keep setting in `inav.c` |
| `e->ai0/ai1/ai2` | 5 | Keep setting in `inav.c` — from `ion.ai[0..2]` |
| `e->tow` | 5 | Keep setting in `inav.c` — from `tow_out` param |
| `e->a0g/a1g/t0g/wn0g` | 10 | Keep setting in `inav.c` — from `ion.a0g/a1g/t0g/wn0g` |
| `e->ggto_valid` | 10 | Keep setting in `inav.c` |

> [!NOTE]
> The library call handles all `ephem_t` fields (orbit, clock, BGD, week, svhlth) and populates a local `Ionoutc_t`. The wrapper in `inav.c` then copies the receiver-specific results back to `ephem_t` fields from that local `Ionoutc_t`.

### `e1b_inav_feed` uses `eph.tow` for anchor

```c
// inav.c line 347 — must still work after the change
nav->anchor_tow_sec = (double)nav->eph.tow + E1B_INAV_DECODE_LATENCY_SEC;
```
This requires `e->tow` to still be set when word_type == 5.

### Unit test `test_encode_decode_word_roundtrip` calls the old function directly

```c
// tests/unit/test_inav.c line 160
e1b_inav_decode_ephemeris_word(&dst, &w);
```
This test must be updated or the old function signature kept as a thin wrapper.

## User Review Required

> [!IMPORTANT]
> **Strategy choice**: Should `e1b_inav_decode_ephemeris_word()` be:
> - **(A) Kept as a thin wrapper** around `galileo_inav_sbf2eph()` — no changes to callers, no changes to `inav.h` — just the body is replaced. This preserves the public API and all unit tests.
> - **(B) Removed entirely** — callers in `e1b_inav_feed()` and `test_encode_decode_word_roundtrip` updated to call the library function directly. Signature also removed from `inav.h`.
>
> **I recommend (A)** — simpler, safer, and preserves the existing unit-test coverage without churn.

> [!WARNING]
> The `e1b_inav_encode_word()` function in `inav.c` reads receiver-specific `ephem_t` fields like `e->ai0`, `e->iono_storm`, `e->tow`, `e->a0g`, etc. on the **encoder side**. This function is **not** being replaced in this change — only the decoder function is targeted. The encoder remains as-is.

## Proposed Changes

### `source/mac` — Replace decoder body

#### [MODIFY] [`inav.c`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/source/mac/inav.c)

**Remove** the three bit-helpers used only by the decoder (`ubits`, `sbits`, `reverse8`) — but **keep** the `bits_to_u32` helper which is used by `assemble()`.

**Replace** `e1b_inav_decode_ephemeris_word()` with a thin wrapper that:
1. Packs `word->bits[128]` (1 bit/byte) into `nav[16]` (8 bits/byte)
2. Calls `galileo_inav_sbf2eph()` with a local `Ionoutc_t` and `tow_out`
3. Copies receiver-specific fields back from `Ionoutc_t` into `ephem_t`
4. Updates `eph_mask`

```diff
-/* --- field readers over one-bit-per-byte word (0-indexed pos) --- */
-static uint32_t ubits(const uint8_t *bits, int pos, int len)
-{
-    uint32_t v = 0;
-    for (int i = 0; i < len; i++) v = (v << 1) | (bits[pos + i] & 1u);
-    return v;
-}
-static int32_t sbits(const uint8_t *bits, int pos, int len)
-{
-    int shift = 32 - len;
-    return ((int32_t)(ubits(bits, pos, len) << shift)) >> shift;
-}
-static uint8_t reverse8(uint8_t v)
-{
-    v = (uint8_t)((v >> 4) | (v << 4));
-    v = (uint8_t)(((v & 0xCC) >> 2) | ((v & 0x33) << 2));
-    v = (uint8_t)(((v & 0xAA) >> 1) | ((v & 0x55) << 1));
-    return v;
-}
-
-void e1b_inav_decode_ephemeris_word(ephem_t *e, const e1b_inav_word_t *word)
-{
-    const uint8_t *b = word->bits;
-    /* helpers using 1-indexed ICD positions */
-    #define U(start, len) ubits(b, (start) - 1, (len))
-    #define S(start, len) ((double)sbits(b, (start) - 1, (len)))
-
-    if (word->word_type >= 1 && word->word_type <= 5)
-        e->eph_mask |= (uint8_t)(1u << word->word_type);
-
-    switch (word->word_type) {
-    case 1:
-        ... [full 65 lines removed]
-    }
-    #undef U
-    #undef S
-}
+/* --- bit-packing helper: 1-bit-per-byte → packed 8-per-byte (MSB first) --- */
+static void pack_bits(const uint8_t *bits128, uint8_t out16[16])
+{
+    memset(out16, 0, 16);
+    for (int i = 0; i < 128; i++)
+        out16[i / 8] |= (uint8_t)((bits128[i] & 1u) << (7 - (i % 8)));
+}
+
+void e1b_inav_decode_ephemeris_word(ephem_t *e, const e1b_inav_word_t *word)
+{
+    /* Pack one-bit-per-byte into the 16-byte packed format expected by
+     * galileo_inav_sbf2eph() (8 bits per byte, MSB first, ICD bit 1 = byte[0] bit 7). */
+    uint8_t nav[16];
+    pack_bits(word->bits, nav);
+
+    /* Call the library decoder; capture iono / GGTO into a local struct
+     * and TOW as a separate output. */
+    Ionoutc_t ion;
+    memset(&ion, 0, sizeof(ion));
+    double tow = 0.0;
+    galileo_inav_sbf2eph(nav, (int)word->word_type, e, &ion, &tow);
+
+    /* Update the receiver-specific tracking bitmask for words 1–5. */
+    if (word->word_type >= 1 && word->word_type <= 5)
+        e->eph_mask |= (uint8_t)(1u << word->word_type);
+
+    /* Copy word-5 ionosphere / health fields back into receiver-side ephem_t. */
+    if (word->word_type == 5) {
+        e->ai0          = ion.ai[0];
+        e->ai1          = ion.ai[1];
+        e->ai2          = ion.ai[2];
+        e->iono_storm   = (uint8_t)ion.ai[3];
+        e->gal_iono_valid = true;
+        e->tow          = (uint32_t)tow;
+    }
+
+    /* Copy word-10 GGTO fields back into receiver-side ephem_t. */
+    if (word->word_type == 10) {
+        e->a0g        = ion.a0g;
+        e->a1g        = ion.a1g;
+        e->t0g        = ion.t0g;
+        e->wn0g       = ion.wn0g;
+        e->ggto_valid = true;
+    }
+}
```

**Add `#include` for the library header** (it's already transitively available via `ephemeris.h`, but make the dependency on `galileo_inav_sbf2eph` explicit with a comment):

The library's `galileo_inav_sbf2eph()` is declared in `lib/libgnss-ephemeris/include/ephemeris.h`, which is already included via `inav.h → ephemeris.h → lib/libgnss-ephemeris/include/ephemeris.h`. No new `#include` line is needed.

Also **remove** the `constants.h` include if `E1B_P2_*` constants are no longer used in this file — but they **are** still used by `e1b_inav_encode_word()`, so keep it.

**Summary of net lines removed from `inav.c`:** ~70 lines (three helpers + full old switch body) replaced by ~25 lines (pack helper + thin wrapper).

---

### Header cleanup (optional, separate from this PR)

> [!NOTE]
> `e1b_inav_decode_ephemeris_word` remains declared in [`inav.h`](file:///home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b/include/inav.h) — no change needed since the function signature is preserved.

---

## Verification Plan

### Automated Tests

```bash
# Build the standalone library (always passes regardless of receiver build issues)
cd /home/shu/Documents/GNSS-Receiver/libgnss-recv-e1b
cmake --build build_ephem --target gnss-ephemeris -j$(nproc)

# Compile inav.c in isolation to check for errors / warnings
gcc -std=c11 -Wall -Wextra -Wpedantic \
    -I include \
    -I lib/libgnss-ephemeris/include \
    -I lib/libgnss-util/include \
    -I lib/libgnss-coding/inc \
    -c source/mac/inav.c -o /tmp/inav.o
```

### Manual Verification

1. Confirm `e1b_inav_decode_ephemeris_word()` still produces the same `ephem_t` values for all word types 1–5 and 10 (the `pack_bits` adapter is the only new logic — verify it is correct).
2. Check that `inavtest` and `test_inav` still pass end-to-end (the round-trip test at line 160 calls `e1b_inav_decode_ephemeris_word` directly and checks all orbit/clock fields).

### Pack-bits correctness proof

The one-bit-per-byte format has `bits[i]` = 0 or 1 for ICD bit `i+1`.
The packed format has byte `i/8`, bit `7 - (i%8)` = ICD bit `i+1`.

```
bits[0] (ICD bit 1) → nav[0] bit 7   ✓ (MSB of first byte)
bits[7] (ICD bit 8) → nav[0] bit 0   ✓ (LSB of first byte)
bits[8] (ICD bit 9) → nav[1] bit 7   ✓ (MSB of second byte)
```

This matches the packed convention used by `galileo_inav_sbf2eph()`'s `ubits()`:
```c
// in inav2ephemeris.c
int idx = start + i;  // 0-indexed
val = (val << 1) | ((bits[idx / 8] >> (7 - (idx % 8))) & 1u);
```
The mapping is bijective and bit-perfect. ✓
