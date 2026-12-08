# OTT3R

OTT3R is a three-band upward and downward compressor, a WebCLAP audio effect for openDAW.

Everything here is written from scratch: the DSP (`ott.cpp`: Linkwitz-Riley crossovers, a linked peak detector per band,
a static curve with an upward and a downward part) and the plugin page (`index.html`, a single self-contained file with
no libraries, fonts or images). No samples, data files or third-party code are shipped. The CLAP headers (free-audio,
MIT) are provided by the build.

The idea follows the OTT preset (Xfer Records, Ableton). This is an independent implementation and not affiliated with
either company.

## Parameters

All 18 parameters are automatable. Names are as they appear in the host's parameter list.

| Parameter | Range | Default | What it does |
|---|---|---|---|
| Depth | 0 to 100 % | 100 % | The overall amount of compression, upward and downward together. At 0 % the compressor does nothing. |
| Upward | 0 to 200 % | 100 % | How strongly quiet parts are lifted. Scales only the upward side. At 0 % nothing is lifted. |
| Downward | 0 to 200 % | 100 % | How strongly loud parts are pushed down. Scales only the downward side. At 0 % nothing is reduced. |
| Time | 25 to 400 % | 100 % | Scales the attack and release times of all three bands. Below 100 % the compressor reacts faster, above 100 % slower. |
| Low / Mid / High Gain | -12 to +12 dB | 0 dB | A trim for each band, applied after its compression. |
| In Gain | -12 to +12 dB | 0 dB | Level into the compressor. Raises or lowers how much of the signal reaches the thresholds. |
| Out Gain | -12 to +12 dB | 0 dB | Level out of the compressor. |
| Mix | 0 to 100 % | 100 % | Dry/wet. 100 % is only the compressed signal. |
| Low Downward Threshold | -72 to 0 dB | -22 dB | Above this level the low band is pushed down. |
| Low Upward Threshold | -72 to 0 dB | -42 dB | Below this level the low band is lifted. |
| Mid Downward Threshold | -72 to 0 dB | -24 dB | The same for the mid band. |
| Mid Upward Threshold | -72 to 0 dB | -44 dB | The same for the mid band. |
| High Downward Threshold | -72 to 0 dB | -26 dB | The same for the high band. |
| High Upward Threshold | -72 to 0 dB | -46 dB | The same for the high band. |
| Low/Mid Crossover | 40 to 800 Hz | 88.3 Hz | Where the low band ends and the mid band starts. |
| Mid/High Crossover | 1 to 12 kHz | 2.5 kHz | Where the mid band ends and the high band starts. |

Between a band's two thresholds the signal is left alone; the wider that zone, the gentler the effect. The upward
threshold can never lie above the downward threshold of the same band (if it is set higher, the downward one wins).

In the plugin's page the thresholds are the two lines in each band's display: the green line is the downward
threshold, the yellow line the upward one. Drag a line to move one threshold, or drag between the lines to move both.
The slim bar beside each display shows the gain change of that band (orange = reduced, green = lifted), the blue bar
inside the display the band's level.

## How it works

The input is split into three bands with Linkwitz-Riley (4th order) crossovers, phase-aligned so the bands add up to
the original. Each band has one level detector, shared by both channels so the stereo image stays put. Above the
downward threshold the band is compressed 8:1, below the upward threshold it is lifted at 4:1, up to 24 dB (then scaled
by Upward). The lift fades out for very quiet signals (between -90 and -60 dB) so the noise floor is not amplified.
Fixed per band, before Time scales them: attack/release of 18/140 ms (low), 10/100 ms (mid) and 4/60 ms (high). A soft
limiter above 0.9 keeps extreme settings from clipping the output. The plugin's saved state holds no parameter values.

## Notes for the review

- `module.wasm` imports nothing but WASI, exports `clap_entry`, `malloc` and the function table, and has no threads.
- The page talks to the module only through `clap.webview`, and follows openDAW's device panel rules: it is laid out
  at 330 x 176 and scaled, parameters are reported with gestures, hover is reported with `clap.param-hovered`, and the
  page has no double-click, right-click or wheel handling of its own.
- The plugin's state holds a version number only. The parameter values live in openDAW's parameter boxes, so automation
  does not change the state.
- The page loads nothing from the network except an optional web font (Rubik, with a system font as the fallback).
