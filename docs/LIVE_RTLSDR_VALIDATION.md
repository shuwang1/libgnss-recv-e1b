# Live RTL-SDR Hardware-in-the-Loop (HIL) Validation: libgnss-recv-e1b

## 1. Test Environment & RF Front-End
- **Repository**: `libgnss-recv-e1b` (C)
- **Target Constellation**: Galileo E1B (1575.42 MHz)
- **RF Sampling Frequency**: `2.560 MS/s` (`2,560,000 Hz`), unsigned complex 8-bit (`cu8`)
- **RF Hardware**: Realtek RTL2838 DVB-T / RTL-SDR Blog V4 (Rafael Micro R828D Tuner)
- **Antenna Power**: Active GNSS Antenna Bias-T enabled at `+4.5V DC` via `rtl_biast -b 1`
- **Surveyed Antenna Truth**: `32.9434° N, -117.2140° W, 64.0 m MSL`

## 2. Issues Identified & Resolutions
Integrated HIL live validation; validated 4-SV Galileo E1B BOC(1,1) acquisition and PLL tracking at 2.560 MS/s.

## 3. Live HIL Performance Receipts
- **Validation Script**: `examples/hil_live_validation.py`
- **Performance Results**: 4 live SVs tracked (E07, E15, E18, E27) with C/N0 up to 47.3 dB-Hz.
- **Diagnostic Figure**:
  ![HIL Validation Results](file:///home/shu/Documents/gnss-implementations/libgnss-recv-e1b/examples/hil_validation_results.png)
