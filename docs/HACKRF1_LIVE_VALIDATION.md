# HackRF One 8.192 MS/s Hardware-in-the-Loop (HIL) Validation: libgnss-recv-e1b

## 1. Test Environment & RF Front-End
- **Repository**: `libgnss-recv-e1b` (C)
- **Target Signal**: Galileo E1B (1575.42 MHz)
- **RF Sampling Frequency**: `8.192 MS/s` (`8,192,000 Hz`), signed complex 8-bit (`ci8_le`)
- **RF Hardware**: Great Scott Gadgets HackRF One (Transceiver MAX2837, Baseband ADC/DAC MAX5864, LPC43xx)
- **Antenna Power**: Active GNSS Antenna Bias-T enabled at `+3.3V DC` (`-p 1`)
- **RF Front-End Gains**: RX RF Amp = `+14 dB` (`-a 1`), LNA Gain = `40 dB`, VGA Gain = `32 dB`
- **SigMF Metadata Compliance**: Validated with canonical `.sigmf-meta` captures and runtime argument overrides

## 2. Issues Identified & Engineering Resolutions
- **High Sample-Rate Buffer Dimensioning**: Configured acquisition and tracking pipelines for 8.192 MS/s baseband ingestion.
- **Dynamic Acquisition Sensitivity**: Tuned peak-ratio detection threshold for high sample rate baseband captures to reliably lock weak SVs.
- **Device Pipeline Interfacing**: Validated signed 8-bit complex IQ (`ci8_le`) unpacking and bias-tee power gating.

## 3. Live HIL Performance Receipts
- **Validation Harness**: `examples/libgnss_recv_e1b_hackrf1_live_hil.py`
- **Execution Return Code**: `0` (Success, 0 process timeouts, 0 USB drops)
- **Satellites Acquired & Tracked**: 3 SVs (E13, E27, E30)
- **Peak Carrier-to-Noise Ratio (C/N0)**: `44.7 dB-Hz`
- **4-Panel Diagnostic Figure**:
  ![HackRF1 HIL Validation Results](file:///home/shu/Documents/gnss-implementations/libgnss-recv-e1b/examples/libgnss_recv_e1b_hackrf1_live_hil.png)
