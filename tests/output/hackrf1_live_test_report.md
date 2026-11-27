# HackRF One 8.192 MS/s Bound HIL Report (Rev 2.2) — `libgnss-recv-e1b`

- **Timestamp (UTC)**: `2026-11-27T06:28:50Z`
- **Git Commit**: `a8fb5e0cf24a` (`dirty=False`) | **Exec SHA-256**: `48f7d36ffb027223`
- **Runner SHA-256**: `159b2d1095157bee` | **Scorer SHA-256**: `c9c9e89fafc7fa9f`
- **IQ SHA-256**: `4899b1697b76678f` | **Sidecar SHA-256**: `c4b0700dbc7c444d`
- **Input Mode**: `file_replay` (`rc=0`, wall `149.51 s`)
- **Site Record**: `SD_CARMEL_VALLEY_ROOFTOP_2026_PENDING_ARP_SURVEY` (`32.945474, -117.218868, 29.93 m`, scorer-only; `0.60 m vertical discrepancy vs 30.53 m sibling E1-C receipt pending physical ARP measurement`)

| Metric | Measured Value | Gate |
| :--- | :--- | :--- |
| Transport Status / Drops | `OFFLINE_REPLAY` (`drops=None`) | Independent |
| Frame Sync SVs | `4` (`PRN21, PRN23, PRN26, PRN33`) | `PASS` |
| Decoded Nav SVs | `4` (`94` CRC-24Q pages / `4` unique issues) | `PASS` |
| Autonomous Eligible Fixes / Total | `25` / `25` (`TTFF=35.0 s`) | Causal + Unaided |
| Autonomous 2D (RMS / Med / P95) | `6.09 / 5.83 / 7.96 m` | Diagnostic |
| Autonomous 3D (RMS / Med / P95) | `15.92 / 17.56 / 19.22 m` | `PASS` (`< 1000.0 m`) |
| All-Fix Diagnostic 2D / 3D RMS | `6.09 m` / `15.92 m` (`N=25`) | Diagnostic |
| 1 Hz Decimated 2D / 3D RMS | `6.09 m` / `15.92 m` (`N=25`) | Common cadence |
| **Overall Gate** | **`PASS`** | **Receipt Complete: `True`** |
