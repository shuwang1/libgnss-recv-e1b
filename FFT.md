# Compile-Time FFT Linkage Manual (`libgnss-recv-e1b` ↔ `libgnss-util` ↔ `PFFFT` / `KissFFT`)

This manual explains how **`libgnss-recv-e1b`** (**Galileo E1-B I/NAV CBOC(6,1,1/11) (1575.42 MHz)** C receiver) links with the shared 1D Parallel Code Phase Search (PCPS) acquisition engine in **`libgnss-util`** and how to switch between **`PFFFT`** (default SIMD FFT) and **`KissFFT`** (`git@github.com:mborgerding/kissfft.git`) at compile time.

---

## 1. Signal & FFT Acquisition Parameters in `libgnss-recv-e1b`

| Parameter | Value |
| :--- | :--- |
| **Signal Band** | Galileo E1-B I/NAV CBOC(6,1,1/11) (1575.42 MHz) |
| **Primary Spreading Code** | 4092 chips (4.0 ms period @ 1.023 Mcps) |
| **Acquisition Algorithm** | Non-coherent / Differential-coherent 1D PCPS (`acquisition_proc_ex`) |
| **Example Transform Sizing** | `2.484 MS/s -> 9936 samples/period -> 2*N = 19872 -> fftlen = 20000 (16 * 2^3 * 5^4)` |
| **CMake Target** | `libgnss-recv-e1b-core` |
| **Default FFT Backend** | **PFFFT** (`-DUSE_KISSFFT=OFF` / `-DGNSS_FFT_BACKEND=PFFFT`) |
| **Optional FFT Backend** | **KissFFT** (`-DUSE_KISSFFT=ON` / `-DGNSS_FFT_BACKEND=KISSFFT`) |

---

## 2. Compile-Time Linkage Architecture

`libgnss-recv-e1b` does not call `pffft_*` or `kiss_fft_*` directly in its acquisition state machine. Instead, it links against `libgnss-util`'s acquisition workspace (`Acquisition_Compute_t` in `lib/libgnss-util/include/acquisition_compute_1d.h`).

Inside `lib/libgnss-util/source/acquisition/acquisition_compute_1d.c`, a compile-time preprocessor guard binds either **PFFFT** or **KissFFT**:

```
+-----------------------------------------------------------------------+
| libgnss-recv-e1b                                                      |
|   Acquisition Layer calls libgnss-util ABI:                           |
|     - acquisition_compute_create(nsamp, nfreq)                        |
|     - acquisition_set_code_replica(cpt, rcode, nsamp)                 |
|     - acquisition_proc*(acq, samples, span)                           |
|     - search_peak(&peak, acq, grid, nsamp, nfreq, exclude)            |
+-----------------------------------------------------------------------+
                                   |
                                   v
+-----------------------------------------------------------------------+
| lib/libgnss-util/source/acquisition/acquisition_compute_1d.c          |
|                                                                       |
|  #if defined(GNSS_UTIL_FFT_KISSFFT)    #else (Default: PFFFT)         |
|    #include "kiss_fft.h"                 #include "pffft.h"           |
|    kiss_fft_alloc(...)                   pffft_new_setup(...)         |
|    kiss_fft(...)                         pffft_transform_ordered(...) |
+----------------------------------+------------------------------------+
                 |                                    |
                 v                                    v
+----------------------------------+  +---------------------------------+
| KissFFT (kiss_fft.c)             |  | PFFFT (lib/pffft)               |
| Mixed-radix C99 FFT              |  | SIMD SSE / AVX / NEON FFT       |
+----------------------------------+  +---------------------------------+
```

### Transform Size & Normalization Equivalence
Both backends enforce the exact same 16-sample-aligned mixed-radix transform length:
$$N_{\text{fft}} = 16 \cdot 2^a \cdot 3^b \cdot 5^c \ge 2 N_{\text{code}}$$
- **PFFFT**: `pffft_nearest_transform_size(2 * codelen_sample, PFFFT_COMPLEX, 1)`
- **KissFFT**: `16 * kiss_fft_next_fast_size((2 * codelen_sample + 15) / 16)`

This guarantees identical zero-padding, frequency-bin alignment, and $1 / N_{\text{fft}}^2$ power spectrum normalization across both backends.

---

## 3. Building `libgnss-recv-e1b` with `PFFFT` (Default) or `KissFFT`

### Option A: Default Compile-Time Linkage with `PFFFT`
When no FFT flag is passed (or `-DUSE_KISSFFT=OFF`), `libgnss-recv-e1b` compiles `acquisition_compute_1d.c` with `-DGNSS_UTIL_FFT_PFFFT=1` and links against `lib/pffft`:

```bash
cmake -S . -B build -DUSE_KISSFFT=OFF
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

### Option B: Reconfiguring at Compile Time to Link `KissFFT`
To switch the acquisition engine to **KissFFT** at compile time, pass `-DUSE_KISSFFT=ON` (or `-DGNSS_FFT_BACKEND=KISSFFT`):

```bash
cmake -S . -B build -DUSE_KISSFFT=ON
cmake --build build -j$(nproc)
ctest --test-dir build --output-on-failure
```

#### Supplying a Local `KissFFT` Checkout (Offline Builds)
By default, if `lib/kissfft/kiss_fft.c` is not present locally, CMake's `FetchContent` downloads `mborgerding/kissfft` automatically. For hermetic/offline builds, clone `kissfft` into `lib/kissfft` before running CMake:

```bash
git clone git@github.com:mborgerding/kissfft.git lib/kissfft
cmake -S . -B build -DUSE_KISSFFT=ON
cmake --build build -j$(nproc)
```

---

## 4. Manual Compiler / Linker Invocation (Outside CMake)

If integrating `libgnss-recv-e1b` and `libgnss-util` into a custom Makefile or embedded BSP build system:

### Linking with External `PFFFT`:
```bash
gcc -O3 -std=c11 \
  -DGNSS_UTIL_FFT_PFFFT=1 \
  -Iinclude -Ilib/libgnss-util/include -Ilib/pffft -Ilib/pffft/include/pffft \
  lib/libgnss-util/source/acquisition/*.c \
  lib/pffft/src/pffft.c lib/pffft/src/pffft_common.c \
  -lm -lpthread
```

### Linking with External `KissFFT`:
```bash
gcc -O3 -std=c11 \
  -DGNSS_UTIL_FFT_KISSFFT=1 \
  -Iinclude -Ilib/libgnss-util/include -I/path/to/kissfft \
  lib/libgnss-util/source/acquisition/*.c \
  /path/to/kissfft/kiss_fft.c \
  -lm -lpthread
```

---

## 5. Verifying the Linked FFT Backend at Runtime

You can inspect which FFT library was linked at compile time by calling `acquisition_fft_backend_name()` declared in `acquisition_compute_1d.h`:

```c
#include "acquisition_compute_1d.h"
printf("Linked 1D Acquisition FFT Backend: %s\n", acquisition_fft_backend_name());
/* Outputs "PFFFT" or "KISSFFT" */
```
