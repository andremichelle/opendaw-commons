// ufo.wave by CreativeAct Technologies: visual wavetable synthesizer with two oscillators routed into
// each other through an FM matrix, three assignable LFO envelopes, filter, drive, chorus, delay and reverb.
// An instrument on the openDAW WebCLAP kit (kit/opendaw_kit.h): twelve voices over a mip-mapped morphing wavetable,
// a resonant stereo lowpass per voice, ADSR, three free-running LFO envelopes, and drive, chorus, delay and reverb.
// Slug ufo-wave, display name ufo.wave. Renamed 2026-12-20 before commons submission; earlier builds used a different slug and CLAP id.
#include "opendaw_kit.h"

#include <cstring>
#include <mutex>

using namespace opendaw;

// parameter ids: 0, 1, 2, ... in table order, never reused for another meaning once published
enum : clap_id {
    WT_POS, UNISON, DETUNE, SUB, CUTOFF, RESONANCE, FILT_ENV, ATTACK, DECAY, SUSTAIN, RELEASE,
    LFO1_RATE, LFO1_DEPTH, LFO1_DEST, LFO1_SHAPE, DRIVE, CHORUS, DELAY, REVERB, VOLUME,
    LFO1_ENV,
    LFO2_RATE, LFO2_DEPTH, LFO2_DEST, LFO2_SHAPE, LFO2_ENV,
    LFO3_RATE, LFO3_DEPTH, LFO3_DEST, LFO3_SHAPE, LFO3_ENV,
    OSC2_POS, OSC2_TUNE, OSC1_LVL, OSC2_LVL, FM_1_TO_2, FM_2_TO_1, FM_1_TO_1, FM_2_TO_2, OSC2_FINE,
    ENV2_ATTACK, ENV2_DECAY, ENV2_SUSTAIN, ENV2_RELEASE,
    ENV3_ATTACK, ENV3_DECAY, ENV3_SUSTAIN, ENV3_RELEASE, ENV3_AMT, ENV3_DEST,
    LFO1_SYNC, LFO1_DIV, LFO2_SYNC, LFO2_DIV, LFO3_SYNC, LFO3_DIV,
    LFO1_TRIG, LFO2_TRIG, LFO3_TRIG,
    PARAM_COUNT
};

// The first four destinations keep their original indices, so projects saved before the extra
// destinations existed load with the same routing. New destinations are appended after them.
// Destinations appended in 1.2.0 sit after Off so no saved routing index moves.
static constexpr const char *LFO_DESTS[] = {
    "Cutoff", "Osc1 Pos", "Pitch", "Amp", "Res", "Sub", "Detune", "Drive", "Chorus", "Delay", "Reverb", "Off",
    "Osc2 Pos", "Osc1 Lvl", "Osc2 Lvl", "FM 1>2", "FM 2>1", "FM 1>1", "FM 2>2"
};
static constexpr int LFO_DEST_COUNT = 19;
static constexpr const char *LFO_SHAPES[] = {"Sine", "Tri", "Saw", "Square"};
static constexpr const char *SYNC_MODES[] = {"Hz", "Sync"};
static constexpr const char *TRIG_MODES[] = {"Free", "Retrig", "One-Shot"};
// beats per LFO cycle for each division, dotted and triplet included
static constexpr const char *DIVISIONS[] = {"1/1", "1/2", "1/2.", "1/2T", "1/4", "1/4.", "1/4T", "1/8", "1/8.", "1/8T", "1/16", "1/16T"};
static constexpr double DIVISION_BEATS[] = {4.0, 2.0, 3.0, 4.0 / 3.0, 1.0, 1.5, 2.0 / 3.0, 0.5, 0.75, 1.0 / 3.0, 0.25, 1.0 / 6.0};
static constexpr int DIVISION_COUNT = 12;

static constexpr Param PARAMS[PARAM_COUNT] = {
    Param::knob(WT_POS, "Osc1 Pos", 0.0, 100.0, 35.0, Unit::Percent),
    Param::integer(UNISON, "Unison", 1, 7, 3, Unit::None),
    Param::knob(DETUNE, "Detune", 0.0, 50.0, 14.0, Unit::Cents),
    Param::knob(SUB, "Sub", 0.0, 100.0, 20.0, Unit::Percent),
    Param::knob(CUTOFF, "Cutoff", 40.0, 18000.0, 6500.0, Unit::Hertz, Curve::Exponential),
    Param::knob(RESONANCE, "Res", 0.0, 100.0, 25.0, Unit::Percent),
    Param::knob(FILT_ENV, "Filt Env", 0.0, 100.0, 35.0, Unit::Percent),
    Param::knob(ATTACK, "Attack", 1.0, 2000.0, 5.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(DECAY, "Decay", 10.0, 4000.0, 350.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(SUSTAIN, "Sustain", 0.0, 100.0, 70.0, Unit::Percent),
    Param::knob(RELEASE, "Release", 5.0, 4000.0, 300.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(LFO1_RATE, "LFO1 Rate", 0.01, 20.0, 0.8, Unit::Hertz, Curve::Exponential),
    Param::knob(LFO1_DEPTH, "LFO1 Amt", 0.0, 100.0, 30.0, Unit::Percent),
    Param::choice(LFO1_DEST, "LFO1 Dest", LFO_DESTS, LFO_DEST_COUNT, 0),
    Param::choice(LFO1_SHAPE, "LFO1 Wave", LFO_SHAPES, 4, 0),
    Param::knob(DRIVE, "Drive", 0.0, 100.0, 15.0, Unit::Percent),
    Param::knob(CHORUS, "Chorus", 0.0, 100.0, 20.0, Unit::Percent),
    Param::knob(DELAY, "Delay", 0.0, 100.0, 18.0, Unit::Percent),
    Param::knob(REVERB, "Reverb", 0.0, 100.0, 22.0, Unit::Percent),
    Param::knob(VOLUME, "Volume", -48.0, 6.0, -8.0, Unit::Decibel),
    // Added in 1.1.0, appended so every earlier parameter id keeps its meaning.
    // Env is the LFO envelope fade-in time after a note starts: 0 ms is instant, longer values swell in.
    Param::knob(LFO1_ENV, "LFO1 Env", 0.0, 4000.0, 0.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(LFO2_RATE, "LFO2 Rate", 0.01, 20.0, 0.35, Unit::Hertz, Curve::Exponential),
    Param::knob(LFO2_DEPTH, "LFO2 Amt", 0.0, 100.0, 0.0, Unit::Percent),
    Param::choice(LFO2_DEST, "LFO2 Dest", LFO_DESTS, LFO_DEST_COUNT, 1),
    Param::choice(LFO2_SHAPE, "LFO2 Wave", LFO_SHAPES, 4, 0),
    Param::knob(LFO2_ENV, "LFO2 Env", 0.0, 4000.0, 250.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(LFO3_RATE, "LFO3 Rate", 0.01, 20.0, 2.0, Unit::Hertz, Curve::Exponential),
    Param::knob(LFO3_DEPTH, "LFO3 Amt", 0.0, 100.0, 0.0, Unit::Percent),
    Param::choice(LFO3_DEST, "LFO3 Dest", LFO_DESTS, LFO_DEST_COUNT, 3),
    Param::choice(LFO3_SHAPE, "LFO3 Wave", LFO_SHAPES, 4, 1),
    Param::knob(LFO3_ENV, "LFO3 Env", 0.0, 4000.0, 0.0, Unit::Milliseconds, Curve::Squared),
    // Added in 1.2.0: the second oscillator and the FM routing matrix. Defaults keep the 1.1.x
    // sound exactly: Osc2 level and every FM amount start at 0 until the user raises them.
    Param::knob(OSC2_POS, "Osc2 Pos", 0.0, 100.0, 35.0, Unit::Percent),
    Param::integer(OSC2_TUNE, "Osc2 Tune", -24, 24, 0, Unit::Semitones),
    Param::knob(OSC1_LVL, "Osc1 Lvl", 0.0, 100.0, 100.0, Unit::Percent),
    Param::knob(OSC2_LVL, "Osc2 Lvl", 0.0, 100.0, 0.0, Unit::Percent),
    Param::knob(FM_1_TO_2, "FM 1>2", 0.0, 100.0, 0.0, Unit::Percent),
    Param::knob(FM_2_TO_1, "FM 2>1", 0.0, 100.0, 0.0, Unit::Percent),
    Param::knob(FM_1_TO_1, "FM 1>1", 0.0, 100.0, 0.0, Unit::Percent),
    Param::knob(FM_2_TO_2, "FM 2>2", 0.0, 100.0, 0.0, Unit::Percent),
    Param::knob(OSC2_FINE, "Osc2 Fine", -100.0, 100.0, 0.0, Unit::Cents),
    // Added in 1.3.0, appended so every earlier id keeps its meaning. Env 2 drives Filt Env and
    // defaults to the Env 1 shape, so existing projects sound identical. Env 3 is a modulation
    // envelope, amount 0 by default. LFO sync defaults to free Hz, trigger defaults to Retrig,
    // which matches the 1.2.x envelope retrigger on a fresh phrase.
    Param::knob(ENV2_ATTACK, "Env2 Attack", 1.0, 2000.0, 5.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(ENV2_DECAY, "Env2 Decay", 10.0, 4000.0, 350.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(ENV2_SUSTAIN, "Env2 Sustain", 0.0, 100.0, 70.0, Unit::Percent),
    Param::knob(ENV2_RELEASE, "Env2 Release", 5.0, 4000.0, 300.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(ENV3_ATTACK, "Env3 Attack", 1.0, 2000.0, 5.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(ENV3_DECAY, "Env3 Decay", 10.0, 4000.0, 350.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(ENV3_SUSTAIN, "Env3 Sustain", 0.0, 100.0, 70.0, Unit::Percent),
    Param::knob(ENV3_RELEASE, "Env3 Release", 5.0, 4000.0, 300.0, Unit::Milliseconds, Curve::Squared),
    Param::knob(ENV3_AMT, "Env3 Amt", 0.0, 100.0, 0.0, Unit::Percent),
    Param::choice(ENV3_DEST, "Env3 Dest", LFO_DESTS, LFO_DEST_COUNT, 11),
    Param::choice(LFO1_SYNC, "LFO1 Sync", SYNC_MODES, 2, 0),
    Param::choice(LFO1_DIV, "LFO1 Div", DIVISIONS, DIVISION_COUNT, 4),
    Param::choice(LFO2_SYNC, "LFO2 Sync", SYNC_MODES, 2, 0),
    Param::choice(LFO2_DIV, "LFO2 Div", DIVISIONS, DIVISION_COUNT, 4),
    Param::choice(LFO3_SYNC, "LFO3 Sync", SYNC_MODES, 2, 0),
    Param::choice(LFO3_DIV, "LFO3 Div", DIVISIONS, DIVISION_COUNT, 4),
    Param::choice(LFO1_TRIG, "LFO1 Trig", TRIG_MODES, 3, 1),
    Param::choice(LFO2_TRIG, "LFO2 Trig", TRIG_MODES, 3, 1),
    Param::choice(LFO3_TRIG, "LFO3 Trig", TRIG_MODES, 3, 1)
};

static constexpr Info INFO = {
    "studio.opendaw.commons.ufo-wave", "ufo.wave", "CreativeAct Technologies", "1.5.1", "ufo.wave by CreativeAct Technologies: visual wavetable synthesizer with a 300-preset bank spanning EDM, hip hop and ambient, two oscillators, an FM routing matrix, three assignable LFO envelopes, Env 2/3, tempo-synced LFOs, filter, drive, chorus, delay and reverb.",
    Kind::Instrument, "synthesizer", 856, 980, 800
};

static constexpr int VOICES = 12;
static constexpr int MAX_UNISON = 7;
static constexpr int FRAMES = 16;      // wavetable frames, sine at 0 to bright formant at 1
static constexpr int MIPS = 7;         // mip levels, harmonic caps 1, 2, 4, ... 64
static constexpr int TABLE_SIZE = 512;
static constexpr float PI = 3.14159265358979f;

// one shared read-only table for every instance, built on first activate
static float TABLE[FRAMES][MIPS][TABLE_SIZE];

static void buildTableOnce() {
    for (int frame = 0; frame < FRAMES; frame++) {
        const double t = double(frame) / double(FRAMES - 1);
        const double rolloff = 2.2 - 1.7 * t;                       // harmonics open up as position rises
        const double oddBoost = 1.0 + 1.4 * std::fmax(0.0, t - 0.6) / 0.4;
        const double evenCut = 1.0 - 0.65 * std::fmax(0.0, t - 0.6) / 0.4;
        const double centre = 2.0 + 36.0 * t * t;                   // a formant peak that climbs the table
        const double width = 2.0 + 6.0 * t;
        for (int mip = 0; mip < MIPS; mip++) {
            const double cap = double(1 << mip);
            double peak = 0.0;
            for (int i = 0; i < TABLE_SIZE; i++) {
                double sum = 0.0;
                for (int k = 1; k <= 64; k++) {
                    if (double(k) > cap * 1.5) {continue;}
                    const double fade = std::fmin(1.0, std::fmax(0.0, (cap * 1.5 - k) / (cap * 0.5)));
                    double amp;
                    if (k == 1) {
                        amp = 1.0;
                    } else {
                        const double bump = std::exp(-(k - centre) * (k - centre) / (2.0 * width * width)) *
                                            (0.5 + 1.5 * t) / std::sqrt(double(k));
                        amp = std::pow(double(k), -rolloff) * (k % 2 == 1 ? oddBoost : evenCut) + 0.35 * bump;
                    }
                    sum += amp * fade * std::sin(2.0 * PI * k * i / TABLE_SIZE);
                }
                TABLE[frame][mip][i] = float(sum);
                peak = std::fmax(peak, std::fabs(sum));
            }
            const float scale = peak > 0.0 ? float(0.9 / peak) : 0.0f;
            for (int i = 0; i < TABLE_SIZE; i++) {TABLE[frame][mip][i] *= scale;}
        }
    }
}
static void buildTable() {
    static std::once_flag once;
    std::call_once(once, buildTableOnce);
}

// trilinear read: frame position and mip level from the oscillator, phase wrapped 0..1
static float readTable(float phase, float framePos, float mipPos) {
    const float frame = std::fmin(std::fmax(framePos, 0.0f), 1.0f) * float(FRAMES - 1);
    const float mip = std::fmin(std::fmax(mipPos, 0.0f), float(MIPS - 1));
    const int f0 = int(frame), m0 = int(mip);
    const int f1 = std::fmin(f0 + 1, FRAMES - 1), m1 = std::fmin(m0 + 1, MIPS - 1);
    const float ff = frame - float(f0), mf = mip - float(m0);
    const float index = phase * float(TABLE_SIZE);
    const int i0 = int(index) % TABLE_SIZE;
    const int i1 = (i0 + 1) % TABLE_SIZE;
    const float fi = index - std::floor(index);
    const auto at = [&](int f, int m) {
        return TABLE[f][m][i0] + (TABLE[f][m][i1] - TABLE[f][m][i0]) * fi;
    };
    const float low = at(f0, m0) + (at(f1, m0) - at(f0, m0)) * ff;
    const float high = at(f0, m1) + (at(f1, m1) - at(f0, m1)) * ff;
    return low + (high - low) * mf;
}

struct Voice {
    bool active = false, released = false, pedalHeld = false;
    int key = 0, channel = 0, stage = 0; // envelope: 1 attack, 2 decay, 3 sustain, 4 release
    uint32_t age = 0;
    float phase[2][MAX_UNISON] = {}, prev[2][MAX_UNISON] = {}, subPhase = 0.0f; // per oscillator, prev feeds the FM matrix
    float increment = 0.0f, velocity = 0.0f, envelope = 0.0f;
    float env2 = 0.0f, env3 = 0.0f; int stage2 = 0, stage3 = 0;
    float s1[2] = {0.0f, 0.0f}, s2[2] = {0.0f, 0.0f}; // stereo TPT state variable filter states
};

struct Dsp : DspBase {
    double sampleRate = 48000.0;
    Voice voices[VOICES];
    uint32_t clock = 0;
    Smoothed wtPos, cutoff, resonance, sub, drive, chorus, delayMix, reverbMix, volume;
    Smoothed osc2Pos, osc1Lvl, osc2Lvl, fm12, fm21, fm11, fm22;
    // Three LFO envelopes. Phases start staggered so identical rates do not stack in lockstep.
    float lfoPhase[3] = {0.0f, 0.333333f, 0.666667f};
    float lfoValue[3] = {0.0f, 0.0f, 0.0f};
    float lfoDepth[3] = {0.3f, 0.0f, 0.0f};
    float lfoEnv[3] = {1.0f, 1.0f, 1.0f}; // envelope level, retriggered from 0 on a fresh note
    int lfoTrig[3] = {1, 1, 1}; bool lfoOneShotDone[3] = {false, false, false};
    float env3Level = 0.0f;
    float effectivePos = 0.35f, effectivePos2 = 0.35f, fmActivity = 0.0f;
    float bend = 0.0f, bendTarget = 0.0f;
    bool pedal = false;
    Peak peak[2];

    // effect buffers, allocated in activate, freed in the destructor and before re-allocating
    float *chorusBuf[2] = {nullptr, nullptr};
    float *delayBuf[2] = {nullptr, nullptr};
    float *combBuf[2][4] = {};
    float *allpassBuf[2][2] = {};
    int chorusSize = 0, delaySize = 0, combSize[2][4] = {}, allpassSize[2][2] = {};
    int chorusWrite = 0, delayWrite = 0, combWrite[2][4] = {}, allpassWrite[2][2] = {};
    float combLow[2][4] = {}, delayLow[2] = {0.0f, 0.0f};
    float chorusPhase = 0.0f, delaySamples = 18000.0f;

    ~Dsp() {freeBuffers();}

    void freeBuffers() {
        for (int ch = 0; ch < 2; ch++) {
            delete[] chorusBuf[ch];
            delete[] delayBuf[ch];
            chorusBuf[ch] = delayBuf[ch] = nullptr;
            for (int i = 0; i < 4; i++) {delete[] combBuf[ch][i]; combBuf[ch][i] = nullptr;}
            for (int i = 0; i < 2; i++) {delete[] allpassBuf[ch][i]; allpassBuf[ch][i] = nullptr;}
        }
    }

    void activate(double rate, uint32_t maxFrames, const double *params) {
        (void) maxFrames;
        sampleRate = rate;
        buildTable();
        freeBuffers();
        chorusSize = int(rate * 0.06) + 1;
        delaySize = int(rate * 2.0) + 1;
        static constexpr int COMB_BASE[4] = {1116, 1188, 1277, 1356};
        static constexpr int ALLPASS_BASE[2] = {556, 441};
        for (int ch = 0; ch < 2; ch++) {
            chorusBuf[ch] = new float[chorusSize]();
            delayBuf[ch] = new float[delaySize]();
            for (int i = 0; i < 4; i++) {
                combSize[ch][i] = int(COMB_BASE[i] * rate / 44100.0) + (ch == 1 ? 23 : 0);
                combBuf[ch][i] = new float[combSize[ch][i]]();
            }
            for (int i = 0; i < 2; i++) {
                allpassSize[ch][i] = int(ALLPASS_BASE[i] * rate / 44100.0) + (ch == 1 ? 17 : 0);
                allpassBuf[ch][i] = new float[allpassSize[ch][i]]();
            }
        }
        delaySamples = float(rate * 0.375);
        wtPos.prepare(rate, 15.0, float(params[WT_POS] / 100.0));
        cutoff.prepare(rate, 10.0, float(params[CUTOFF]));
        resonance.prepare(rate, 10.0, float(params[RESONANCE] / 100.0));
        sub.prepare(rate, 15.0, float(params[SUB] / 100.0));
        drive.prepare(rate, 15.0, float(params[DRIVE] / 100.0));
        chorus.prepare(rate, 15.0, float(params[CHORUS] / 100.0));
        delayMix.prepare(rate, 15.0, float(params[DELAY] / 100.0));
        reverbMix.prepare(rate, 15.0, float(params[REVERB] / 100.0));
        volume.prepare(rate, 20.0, dbToGain(params[VOLUME]));
        osc2Pos.prepare(rate, 15.0, float(params[OSC2_POS] / 100.0));
        osc1Lvl.prepare(rate, 15.0, float(params[OSC1_LVL] / 100.0));
        osc2Lvl.prepare(rate, 15.0, float(params[OSC2_LVL] / 100.0));
        fm12.prepare(rate, 15.0, float(params[FM_1_TO_2] / 100.0));
        fm21.prepare(rate, 15.0, float(params[FM_2_TO_1] / 100.0));
        fm11.prepare(rate, 15.0, float(params[FM_1_TO_1] / 100.0));
        fm22.prepare(rate, 15.0, float(params[FM_2_TO_2] / 100.0));
        for (clap_id id = 0; id < PARAM_COUNT; id++) {changed(id, params[id]);}
        lfoDepth[0] = float(params[LFO1_DEPTH] / 100.0);
        lfoDepth[1] = float(params[LFO2_DEPTH] / 100.0);
        lfoDepth[2] = float(params[LFO3_DEPTH] / 100.0);
        reset();
    }

    // everything silent at once: openDAW resets on stop and expects no sound after it
    void reset() {
        for (Voice &voice : voices) {voice = Voice{};}
        lfoPhase[0] = 0.0f;
        lfoPhase[1] = 0.333333f;
        lfoPhase[2] = 0.666667f;
        for (int i = 0; i < 3; i++) {
            lfoValue[i] = 0.0f;
            lfoEnv[i] = 1.0f;
        }
        pedal = false; env3Level = 0.0f;
        peak[0].take(); peak[1].take();
        chorusPhase = 0.0f; fmActivity = 0.0f;
        for (int i = 0; i < 3; i++) {lfoOneShotDone[i] = false;}
        bend = bendTarget = 0.0f;
        for (int ch = 0; ch < 2; ch++) {
            if (chorusBuf[ch] != nullptr) {std::memset(chorusBuf[ch], 0, sizeof(float) * chorusSize);}
            if (delayBuf[ch] != nullptr) {std::memset(delayBuf[ch], 0, sizeof(float) * delaySize);}
            for (int i = 0; i < 4; i++) {
                if (combBuf[ch][i] != nullptr) {std::memset(combBuf[ch][i], 0, sizeof(float) * combSize[ch][i]);}
                combLow[ch][i] = 0.0f;
                combWrite[ch][i] = 0;
            }
            for (int i = 0; i < 2; i++) {
                if (allpassBuf[ch][i] != nullptr) {std::memset(allpassBuf[ch][i], 0, sizeof(float) * allpassSize[ch][i]);}
                allpassWrite[ch][i] = 0;
            }
            delayLow[ch] = 0.0f;
        }
        chorusWrite = delayWrite = 0;
    }

    void changed(clap_id id, double value) {
        switch (id) {
            case WT_POS: wtPos.set(float(value / 100.0)); break;
            case CUTOFF: cutoff.set(float(value)); break;
            case RESONANCE: resonance.set(float(value / 100.0)); break;
            case SUB: sub.set(float(value / 100.0)); break;
            case DRIVE: drive.set(float(value / 100.0)); break;
            case CHORUS: chorus.set(float(value / 100.0)); break;
            case DELAY: delayMix.set(float(value / 100.0)); break;
            case REVERB: reverbMix.set(float(value / 100.0)); break;
            case VOLUME: volume.set(dbToGain(value)); break;
            case OSC2_POS: osc2Pos.set(float(value / 100.0)); break;
            case OSC1_LVL: osc1Lvl.set(float(value / 100.0)); break;
            case OSC2_LVL: osc2Lvl.set(float(value / 100.0)); break;
            case FM_1_TO_2: fm12.set(float(value / 100.0)); break;
            case FM_2_TO_1: fm21.set(float(value / 100.0)); break;
            case FM_1_TO_1: fm11.set(float(value / 100.0)); break;
            case FM_2_TO_2: fm22.set(float(value / 100.0)); break;
            case LFO1_TRIG: lfoTrig[0] = int(std::lround(value)); break;
            case LFO2_TRIG: lfoTrig[1] = int(std::lround(value)); break;
            case LFO3_TRIG: lfoTrig[2] = int(std::lround(value)); break;
            default: break;
        }
    }

    void noteOn(const Note &note, Notes &) {
        // A fresh phrase retriggers every LFO envelope. Notes added while others are held do not,
        // so chords and legato lines keep the swell they started with.
        bool anyHeld = false;
        for (const Voice &voice : voices) {
            if (voice.active && !voice.released) {anyHeld = true; break;}
        }
        for (int i = 0; i < 3; i++) {
            if (lfoTrig[i] == 1 && !anyHeld) {lfoEnv[i] = 0.0f;} // Retrig: fresh phrase
            if (lfoTrig[i] == 2 && !anyHeld) { // One-Shot: restart phase, run one cycle
                lfoEnv[i] = 0.0f; lfoPhase[i] = 0.0f; lfoOneShotDone[i] = false;
            }
        }
        Voice *chosen = nullptr;
        bool sameKey = false;
        for (Voice &voice : voices) {
            if (voice.active && voice.key == note.key && voice.channel == note.channel) {
                chosen = &voice; sameKey = !voice.released; break;
            }
        }
        if (chosen == nullptr) {
            for (Voice &voice : voices) {
                if (!voice.active) {chosen = &voice; break;}
            }
        }
        // all busy: the oldest released voice goes, else the oldest
        if (chosen == nullptr) {
            chosen = &voices[0];
            for (Voice &voice : voices) {
                if ((voice.released && !chosen->released) ||
                    (voice.released == chosen->released && voice.age < chosen->age)) {chosen = &voice;}
            }
        }
        const bool retrigger = sameKey; // a stolen voice restarts clean, no inherited envelope or phase
        chosen->active = true;
        chosen->released = false;
        chosen->pedalHeld = false;
        chosen->key = note.key;
        chosen->channel = note.channel;
        chosen->age = clock++;
        chosen->velocity = float(0.25 + 0.75 * note.velocity);
        chosen->increment = float(keyToHz(note.key) / sampleRate);
        chosen->stage = 1; chosen->stage2 = 1; chosen->stage3 = 1;
        if (!retrigger) {
            for (int i = 0; i < MAX_UNISON; i++) {
                chosen->phase[0][i] = float(i) / float(MAX_UNISON);
                chosen->phase[1][i] = float(i) / float(MAX_UNISON) + 0.25f;
                if (chosen->phase[1][i] >= 1.0f) {chosen->phase[1][i] -= 1.0f;}
                chosen->prev[0][i] = chosen->prev[1][i] = 0.0f;
            }
            chosen->subPhase = 0.0f;
            chosen->envelope = 0.0f; chosen->env2 = 0.0f; chosen->env3 = 0.0f;
            chosen->s1[0] = chosen->s1[1] = chosen->s2[0] = chosen->s2[1] = 0.0f;
        }
    }

    void noteOff(const Note &note, Notes &) {
        for (Voice &voice : voices) {
            if (voice.active && !voice.released && voice.key == note.key && voice.channel == note.channel) {
                if (pedal) {
                    voice.pedalHeld = true;
                } else {
                    voice.released = true;
                    voice.stage = 4; voice.stage2 = 4; voice.stage3 = 4;
                }
            }
        }
    }

    void midi(const uint8_t data[3], Notes &) {
        const int type = data[0] & 0xF0;
        if (type == 0xE0) { // pitch bend, plus or minus two semitones
            const int value = int(data[1]) | (int(data[2]) << 7);
            bendTarget = float(value - 8192) / 8192.0f * 2.0f;
        } else if (type == 0xB0 && (data[1] == 120 || data[1] == 123)) { // all sound / notes off
            pedal = false;
            for (Voice &voice : voices) {
                if (voice.active) {
                    voice.pedalHeld = false;
                    voice.released = true;
                    voice.stage = 4; voice.stage2 = 4; voice.stage3 = 4;
                }
            }
        } else if (type == 0xB0 && data[1] == 121) { // reset all controllers
            bendTarget = 0.0f;
            if (pedal) {
                pedal = false;
                for (Voice &voice : voices) {
                    if (voice.active && voice.pedalHeld) {
                        voice.pedalHeld = false;
                        voice.released = true;
                        voice.stage = 4; voice.stage2 = 4; voice.stage3 = 4;
                    }
                }
            }
        } else if (type == 0xB0 && data[1] == 64) { // sustain pedal
            pedal = data[2] >= 64;
            if (!pedal) {
                for (Voice &voice : voices) {
                    if (voice.active && voice.pedalHeld) {
                        voice.pedalHeld = false;
                        voice.released = true;
                        voice.stage = 4; voice.stage2 = 4; voice.stage3 = 4;
                    }
                }
            }
        }
    }

    uint32_t tail() const {return uint32_t(sampleRate * 5.0);}

    uint32_t meters(float *out, uint32_t capacity) {
        if (capacity < 14) {return 0;}
        float env = 0.0f;
        for (const Voice &voice : voices) {
            if (voice.active) {env = std::fmax(env, voice.envelope);}
        }
        out[0] = peak[0].take();
        out[1] = peak[1].take();
        out[2] = lfoValue[0];
        out[3] = effectivePos;
        out[4] = env;
        out[5] = lfoValue[1];
        out[6] = lfoValue[2];
        out[7] = lfoEnv[0];
        out[8] = lfoEnv[1];
        out[9] = lfoEnv[2];
        out[10] = effectivePos2;
        out[11] = fmActivity;
        float e2 = 0.0f;
        for (const Voice &voice : voices) {if (voice.active) {e2 = std::fmax(e2, voice.env2);}}
        out[12] = e2;
        out[13] = env3Level;
        return 14;
    }

    static float readDelay(const float *buffer, int size, int write, float delay) {
        float read = float(write) - delay;
        while (read < 0.0f) {read += float(size);}
        const int i0 = int(read) % size;
        const int i1 = (i0 + 1) % size;
        const float frac = read - std::floor(read);
        return buffer[i0] + (buffer[i1] - buffer[i0]) * frac;
    }

    void process(Block &block) {
        const double *params = block.params;
        const int unison = std::fmin(MAX_UNISON, std::fmax(1, int(std::lround(params[UNISON]))));
        const float detune = float(params[DETUNE]);
        const float attackStep = float(1000.0 / (params[ATTACK] * sampleRate));
        const float decayFactor = float(std::exp(std::log(0.001) * 1000.0 / (params[DECAY] * sampleRate)));
        const float sustain = float(params[SUSTAIN] / 100.0);
        const float releaseFactor = float(std::exp(std::log(1e-5) * 1000.0 / (params[RELEASE] * sampleRate)));
        const float filtEnv = float(params[FILT_ENV] / 100.0);
        const float attack2Step = float(1000.0 / (params[ENV2_ATTACK] * sampleRate));
        const float decay2Factor = float(std::exp(std::log(0.001) * 1000.0 / (params[ENV2_DECAY] * sampleRate)));
        const float sustain2 = float(params[ENV2_SUSTAIN] / 100.0);
        const float release2Factor = float(std::exp(std::log(1e-5) * 1000.0 / (params[ENV2_RELEASE] * sampleRate)));
        const float attack3Step = float(1000.0 / (params[ENV3_ATTACK] * sampleRate));
        const float decay3Factor = float(std::exp(std::log(0.001) * 1000.0 / (params[ENV3_DECAY] * sampleRate)));
        const float sustain3 = float(params[ENV3_SUSTAIN] / 100.0);
        const float release3Factor = float(std::exp(std::log(1e-5) * 1000.0 / (params[ENV3_RELEASE] * sampleRate)));
        const float env3Amt = float(params[ENV3_AMT] / 100.0);
        const int env3Dest = std::fmin(LFO_DEST_COUNT - 1, std::fmax(0, int(std::lround(params[ENV3_DEST]))));
        // The three LFO envelopes, read once per block. Their phases, depths and envelope levels
        // advance per sample below, so block size never changes the sound.
        static constexpr clap_id LFO_RATE_IDS[3] = {LFO1_RATE, LFO2_RATE, LFO3_RATE};
        static constexpr clap_id LFO_DEPTH_IDS[3] = {LFO1_DEPTH, LFO2_DEPTH, LFO3_DEPTH};
        static constexpr clap_id LFO_DEST_IDS[3] = {LFO1_DEST, LFO2_DEST, LFO3_DEST};
        static constexpr clap_id LFO_SHAPE_IDS[3] = {LFO1_SHAPE, LFO2_SHAPE, LFO3_SHAPE};
        static constexpr clap_id LFO_ENV_IDS[3] = {LFO1_ENV, LFO2_ENV, LFO3_ENV};
        int lfoDest[3], lfoShape[3];
        float lfoRate[3], depthTarget[3], envCoeff[3];
        for (int i = 0; i < 3; i++) {
            lfoDest[i] = std::fmin(LFO_DEST_COUNT - 1, std::fmax(0, int(std::lround(params[LFO_DEST_IDS[i]]))));
            lfoShape[i] = std::fmin(3, std::fmax(0, int(std::lround(params[LFO_SHAPE_IDS[i]]))));
            lfoRate[i] = float(params[LFO_RATE_IDS[i]]);
            depthTarget[i] = float(params[LFO_DEPTH_IDS[i]] / 100.0);
            const double envMs = params[LFO_ENV_IDS[i]];
            // Env is a fade-in: the level reaches about 95 percent at the set time. 0 ms is instant.
            envCoeff[i] = envMs <= 0.1 ? 1.0f
                : float(1.0 - std::exp(-3000.0 / (envMs * sampleRate)));
        }
        // dotted eighth delay, locked to the song tempo when there is one
        const double tempo = block.transport.tempo > 20.0 ? block.transport.tempo : 120.0;
        const float delayTarget = float(std::fmin(0.75 * 60.0 / tempo, 1.9) * sampleRate);
        static constexpr clap_id LFO_SYNC_IDS[3] = {LFO1_SYNC, LFO2_SYNC, LFO3_SYNC};
        static constexpr clap_id LFO_DIV_IDS[3] = {LFO1_DIV, LFO2_DIV, LFO3_DIV};
        bool lfoSync[3]; double lfoBeats[3];
        for (int i = 0; i < 3; i++) {
            lfoSync[i] = std::lround(params[LFO_SYNC_IDS[i]]) == 1;
            const int div = std::fmin(DIVISION_COUNT - 1, std::fmax(0, int(std::lround(params[LFO_DIV_IDS[i]]))));
            lfoBeats[i] = DIVISION_BEATS[div];
            if (lfoSync[i]) {lfoRate[i] = float(tempo / 60.0 / lfoBeats[i]);}
        }

        // unison spread and pan, recomputed per block. Detune factors are per sample below,
        // because an LFO envelope can be linked to Detune.
        float spreadOf[MAX_UNISON], panLeft[MAX_UNISON], panRight[MAX_UNISON];
        for (int i = 0; i < MAX_UNISON; i++) {
            const float spread = unison == 1 ? 0.0f : float(i) / float(unison - 1) * 2.0f - 1.0f;
            spreadOf[i] = spread;
            const float angle = (spread * 0.7f + 1.0f) * PI / 4.0f;
            panLeft[i] = std::cos(angle);
            panRight[i] = std::sin(angle);
        }
        const float unisonGain = 1.0f / std::sqrt(float(unison));
        // smoothing coefficients scaled to the host rate, identical to the tuned values at 44.1 kHz
        const auto rateCoeff = [this](float coeff) {
            return float(1.0 - std::pow(1.0 - double(coeff), 44100.0 / sampleRate));
        };
        const float lfoSmooth = rateCoeff(0.004f), depthSmooth = rateCoeff(0.001f);
        const float bendSmooth = rateCoeff(0.002f), delaySmooth = rateCoeff(0.0005f);
        const auto clamp = [](float value, float low, float high) {
            return std::fmin(high, std::fmax(low, value));
        };

        for (uint32_t frame = 0; frame < block.frames; frame++) {
            // Advance all three LFO envelopes and sum what each one sends to its linked destination.
            // Several envelopes can share a destination; their offsets add, then clamp to a musical range.
            float cutoffOctaves = 0.0f, wtOffset = 0.0f, pitchOffset = 0.0f, ampMod = 1.0f;
            float resOffset = 0.0f, subOffset = 0.0f, detuneOffset = 0.0f;
            float driveOffset = 0.0f, chorusOffset = 0.0f, delayOffset = 0.0f, reverbOffset = 0.0f;
            float osc2PosOffset = 0.0f, osc1LvlOffset = 0.0f, osc2LvlOffset = 0.0f;
            float fm12Offset = 0.0f, fm21Offset = 0.0f, fm11Offset = 0.0f, fm22Offset = 0.0f;
            for (int i = 0; i < 3; i++) {
                if (lfoSync[i] && block.transport.playing && lfoTrig[i] != 2) {
                    const double beatsNow = block.transport.beats + double(frame) * tempo / (60.0 * sampleRate);
                    const double ph = beatsNow / lfoBeats[i];
                    lfoPhase[i] = float(ph - std::floor(ph));
                } else if (!(lfoTrig[i] == 2 && lfoOneShotDone[i])) {
                    lfoPhase[i] += lfoRate[i] / float(sampleRate);
                    if (lfoPhase[i] >= 1.0f) {
                        if (lfoTrig[i] == 2) {lfoPhase[i] = 1.0f; lfoOneShotDone[i] = true;}
                        else {lfoPhase[i] -= std::floor(lfoPhase[i]);}
                    }
                }
                float rawLfo;
                if (lfoTrig[i] == 2 && lfoOneShotDone[i]) {rawLfo = 0.0f;} // one cycle done: fade to no offset
                else switch (lfoShape[i]) {
                    case 1: rawLfo = lfoPhase[i] < 0.5f ? lfoPhase[i] * 4.0f - 1.0f : 3.0f - lfoPhase[i] * 4.0f; break;
                    case 2: rawLfo = lfoPhase[i] * 2.0f - 1.0f; break;
                    case 3: rawLfo = lfoPhase[i] < 0.5f ? 1.0f : -1.0f; break;
                    default: rawLfo = std::sin(2.0f * PI * lfoPhase[i]); break;
                }
                // a few ms of smoothing keeps square and saw click-free
                lfoValue[i] += (rawLfo - lfoValue[i]) * lfoSmooth;
                lfoDepth[i] += (depthTarget[i] - lfoDepth[i]) * depthSmooth;
                lfoEnv[i] += (1.0f - lfoEnv[i]) * envCoeff[i];
                const float mod = lfoValue[i] * lfoDepth[i] * lfoEnv[i];
                switch (lfoDest[i]) {
                    case 0: cutoffOctaves += mod * 3.0f; break;
                    case 1: wtOffset += mod * 0.5f; break;
                    case 2: pitchOffset += mod * 12.0f; break;
                    case 3: ampMod *= 1.0f - lfoDepth[i] * lfoEnv[i] * 0.5f * (0.5f - 0.5f * lfoValue[i]); break;
                    case 4: resOffset += mod * 0.5f; break;
                    case 5: subOffset += mod * 0.5f; break;
                    case 6: detuneOffset += mod * 25.0f; break;
                    case 7: driveOffset += mod * 0.5f; break;
                    case 8: chorusOffset += mod * 0.5f; break;
                    case 9: delayOffset += mod * 0.5f; break;
                    case 10: reverbOffset += mod * 0.5f; break;
                    case 12: osc2PosOffset += mod * 0.5f; break;
                    case 13: osc1LvlOffset += mod * 0.5f; break;
                    case 14: osc2LvlOffset += mod * 0.5f; break;
                    case 15: fm12Offset += mod * 0.5f; break;
                    case 16: fm21Offset += mod * 0.5f; break;
                    case 17: fm11Offset += mod * 0.5f; break;
                    case 18: fm22Offset += mod * 0.5f; break;
                    default: break; // Off
                }
            }
            {
                const float mod = env3Level * env3Amt;
                switch (env3Dest) {
                    case 0: cutoffOctaves += mod * 3.0f; break;
                    case 1: wtOffset += mod * 0.5f; break;
                    case 2: pitchOffset += mod * 12.0f; break;
                    case 3: ampMod *= 1.0f - mod * 0.5f; break;
                    case 4: resOffset += mod * 0.5f; break;
                    case 5: subOffset += mod * 0.5f; break;
                    case 6: detuneOffset += mod * 25.0f; break;
                    case 7: driveOffset += mod * 0.5f; break;
                    case 8: chorusOffset += mod * 0.5f; break;
                    case 9: delayOffset += mod * 0.5f; break;
                    case 10: reverbOffset += mod * 0.5f; break;
                    case 12: osc2PosOffset += mod * 0.5f; break;
                    case 13: osc1LvlOffset += mod * 0.5f; break;
                    case 14: osc2LvlOffset += mod * 0.5f; break;
                    case 15: fm12Offset += mod * 0.5f; break;
                    case 16: fm21Offset += mod * 0.5f; break;
                    case 17: fm11Offset += mod * 0.5f; break;
                    case 18: fm22Offset += mod * 0.5f; break;
                    default: break;
                }
            }
            bend += (bendTarget - bend) * bendSmooth;

            const float pos = wtPos.next();
            effectivePos = clamp(pos + clamp(wtOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float baseCutoff = cutoff.next();
            const float damping = 2.0f - 1.9f * clamp(resonance.next() + clamp(resOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float subLevel = clamp(sub.next() + clamp(subOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float pitchSemitones = bend + clamp(pitchOffset, -24.0f, 24.0f);
            const float pitchFactor = std::exp2(pitchSemitones / 12.0f);
            ampMod = clamp(ampMod, 0.05f, 1.0f);
            const float cutoffLfoOctaves = clamp(cutoffOctaves, -6.0f, 6.0f);
            const float detuneEff = clamp(detune + clamp(detuneOffset, -37.5f, 37.5f), 0.0f, 50.0f);
            float detuneFactor[MAX_UNISON];
            for (int i = 0; i < MAX_UNISON; i++) {
                detuneFactor[i] = std::exp2(spreadOf[i] * detuneEff / 1200.0f);
            }
            // Second oscillator and FM matrix amounts. Every amount can also be sent from any
            // LFO envelope linked to it, so the matrix itself moves under modulation.
            effectivePos2 = clamp(osc2Pos.next() + clamp(osc2PosOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float lvl1 = clamp(osc1Lvl.next() + clamp(osc1LvlOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float lvl2 = clamp(osc2Lvl.next() + clamp(osc2LvlOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float fmDepth = 0.35f; // 100 percent amount is 0.35 cycles of phase modulation
            const float amt12 = clamp(fm12.next() + clamp(fm12Offset, -0.75f, 0.75f), 0.0f, 1.0f) * fmDepth;
            const float amt21 = clamp(fm21.next() + clamp(fm21Offset, -0.75f, 0.75f), 0.0f, 1.0f) * fmDepth;
            const float amt11 = clamp(fm11.next() + clamp(fm11Offset, -0.75f, 0.75f), 0.0f, 1.0f) * fmDepth;
            const float amt22 = clamp(fm22.next() + clamp(fm22Offset, -0.75f, 0.75f), 0.0f, 1.0f) * fmDepth;
            fmActivity = std::fmax(std::fmax(amt12, amt21), std::fmax(amt11, amt22)) / fmDepth;
            const float osc2Factor = std::exp2(float(params[OSC2_TUNE]) / 12.0f +
                                               float(params[OSC2_FINE]) / 1200.0f);
            const auto wrap = [](float phase) {return phase - std::floor(phase);};

            float sum[2] = {0.0f, 0.0f};
            for (Voice &voice : voices) {
                if (!voice.active) {continue;}
                switch (voice.stage) {
                    case 1:
                        voice.envelope = std::fmin(1.0f, voice.envelope + attackStep);
                        if (voice.envelope >= 1.0f) {voice.stage = 2;}
                        break;
                    case 2:
                        voice.envelope = sustain + (voice.envelope - sustain) * decayFactor;
                        if (std::fabs(voice.envelope - sustain) < 0.001f) {voice.stage = 3;}
                        break;
                    case 3: // sustain follows the knob while held
                        voice.envelope = sustain + (voice.envelope - sustain) * decayFactor;
                        break;
                    case 4:
                        voice.envelope *= releaseFactor;
                        if (voice.envelope < 1e-5f) {voice.active = false; voice.stage = 0;}
                        break;
                    default: break;
                }
                if (!voice.active) {continue;}
                const auto advance = [](float &level, int &stage, float aStep, float dFactor,
                                        float sustainLevel, float rFactor) {
                    switch (stage) {
                        case 1: level = std::fmin(1.0f, level + aStep); if (level >= 1.0f) {stage = 2;} break;
                        case 2: level = sustainLevel + (level - sustainLevel) * dFactor;
                                if (std::fabs(level - sustainLevel) < 0.001f) {stage = 3;} break;
                        case 3: level = sustainLevel + (level - sustainLevel) * dFactor; break;
                        case 4: level *= rFactor; if (level < 1e-5f) {level = 0.0f; stage = 0;} break;
                        default: break;
                    }
                };
                advance(voice.env2, voice.stage2, attack2Step, decay2Factor, sustain2, release2Factor);
                advance(voice.env3, voice.stage3, attack3Step, decay3Factor, sustain3, release3Factor);

                // Mip levels from the note pitch once per voice, not per unison oscillator.
                const float baseIncrement = voice.increment * pitchFactor;
                const float mip = std::fmin(float(MIPS - 1),
                    std::fmax(0.0f, std::log2(0.45f / std::fmax(baseIncrement, 1e-6f))));
                const float mip2 = std::fmin(float(MIPS - 1),
                    std::fmax(0.0f, std::log2(0.45f / std::fmax(baseIncrement * osc2Factor, 1e-6f))));
                // An oscillator nobody hears and nothing routes from costs no table read.
                const bool hear1 = lvl1 > 0.001f || amt11 > 0.001f || amt12 > 0.001f;
                const bool hear2 = lvl2 > 0.001f || amt21 > 0.001f || amt22 > 0.001f;
                float osc[2] = {0.0f, 0.0f};
                for (int i = 0; i < unison; i++) {
                    const float increment = voice.increment * detuneFactor[i] * pitchFactor;
                    const float increment2 = increment * osc2Factor;
                    // FM routing matrix: each oscillator phase-modulates the other and itself.
                    // The modulating signal is the previous sample, so mutual FM stays causal
                    // and bounded at any amount.
                    const float mod1 = amt11 * voice.prev[0][i] + amt21 * voice.prev[1][i];
                    const float mod2 = amt12 * voice.prev[0][i] + amt22 * voice.prev[1][i];
                    const float sample1 = hear1 ? readTable(wrap(voice.phase[0][i] + mod1), effectivePos, mip) : 0.0f;
                    const float sample2 = hear2 ? readTable(wrap(voice.phase[1][i] + mod2), effectivePos2, mip2) : 0.0f;
                    voice.prev[0][i] = flush(sample1);
                    voice.prev[1][i] = flush(sample2);
                    const float mixed = sample1 * lvl1 + sample2 * lvl2;
                    osc[0] += mixed * panLeft[i];
                    osc[1] += mixed * panRight[i];
                    voice.phase[0][i] = wrap(voice.phase[0][i] + increment);
                    voice.phase[1][i] = wrap(voice.phase[1][i] + increment2);
                }
                const float subSample = std::sin(2.0f * PI * voice.subPhase) * subLevel * 0.8f;
                voice.subPhase += voice.increment * 0.5f * pitchFactor;
                if (voice.subPhase >= 1.0f) {voice.subPhase -= std::floor(voice.subPhase);}
                osc[0] = osc[0] * unisonGain + subSample;
                osc[1] = osc[1] * unisonGain + subSample;

                const float hz = std::fmin(float(sampleRate) * 0.45f,
                    baseCutoff * std::exp2(filtEnv * voice.env2 * 4.0f + cutoffLfoOctaves));
                const float g = std::tan(PI * hz / float(sampleRate));
                const float a1 = 1.0f / (1.0f + g * (g + damping));
                const float level = voice.envelope * voice.velocity * ampMod;
                for (int ch = 0; ch < 2; ch++) {
                    const float high = (osc[ch] - (damping + g) * voice.s1[ch] - voice.s2[ch]) * a1;
                    const float band = g * high + voice.s1[ch];
                    const float lowpass = g * band + voice.s2[ch];
                    voice.s1[ch] = flush(g * high + band);
                    voice.s2[ch] = flush(g * band + lowpass);
                    sum[ch] += lowpass * level;
                }
            }

            // effects chain: drive, chorus, dotted-eighth delay, reverb, volume.
            // Each amount can also be moved by any LFO envelope linked to it.
            const float driveAmount = clamp(drive.next() + clamp(driveOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float chorusAmount = clamp(chorus.next() + clamp(chorusOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float delayAmount = clamp(delayMix.next() + clamp(delayOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float reverbAmount = clamp(reverbMix.next() + clamp(reverbOffset, -0.75f, 0.75f), 0.0f, 1.0f);
            const float outLevel = volume.next();
            chorusPhase += 0.35f / float(sampleRate);
            if (chorusPhase >= 1.0f) {chorusPhase -= 1.0f;}
            delaySamples += (delayTarget - delaySamples) * delaySmooth;

            float wet[2];
            for (int ch = 0; ch < 2; ch++) {
                float signal = sum[ch] * 0.35f;
                if (driveAmount > 0.001f) {
                    const float gain = 1.0f + driveAmount * 9.0f;
                    signal = std::tanh(signal * gain) / std::sqrt(gain) * (1.0f + driveAmount * 0.5f);
                }
                chorusBuf[ch][chorusWrite] = flush(signal);
                const float chorusDelay = float(sampleRate) *
                    (0.014f + 0.006f * std::sin(2.0f * PI * (chorusPhase + (ch == 1 ? 0.25f : 0.0f))));
                const float chorused = readDelay(chorusBuf[ch], chorusSize, chorusWrite, chorusDelay);
                signal += chorused * chorusAmount * 0.6f;

                const float delayed = readDelay(delayBuf[ch], delaySize, delayWrite, delaySamples);
                delayLow[ch] = flush(delayLow[ch] + 0.3f * (delayed - delayLow[ch]));
                delayBuf[ch][delayWrite] = flush(signal + delayLow[ch] * 0.38f);
                signal += delayed * delayAmount * 0.7f;

                float reverbSum = 0.0f;
                for (int i = 0; i < 4; i++) {
                    const int index = combWrite[ch][i];
                    const float combOut = combBuf[ch][i][index];
                    combLow[ch][i] = flush(combLow[ch][i] + 0.25f * (combOut - combLow[ch][i]));
                    combBuf[ch][i][index] = flush(signal * 0.5f + combLow[ch][i] * 0.78f);
                    combWrite[ch][i] = (index + 1) % combSize[ch][i];
                    reverbSum += combOut;
                }
                float reverbed = reverbSum * 0.25f;
                for (int i = 0; i < 2; i++) {
                    const int index = allpassWrite[ch][i];
                    const float buffered = allpassBuf[ch][i][index];
                    const float out = buffered - reverbed * 0.5f;
                    allpassBuf[ch][i][index] = flush(reverbed + buffered * 0.5f);
                    allpassWrite[ch][i] = (index + 1) % allpassSize[ch][i];
                    reverbed = out;
                }
                wet[ch] = signal + reverbed * reverbAmount * 0.9f;
            }
            chorusWrite = (chorusWrite + 1) % chorusSize;
            delayWrite = (delayWrite + 1) % delaySize;

            for (int ch = 0; ch < 2; ch++) {
                const float out = wet[ch] * outLevel;
                block.output[ch][frame] += out;
                peak[ch].feed(out);
            }
            env3Level = 0.0f;
            for (const Voice &voice : voices) {
                if (voice.active) {env3Level = std::fmax(env3Level, voice.env3);}
            }
        }
    }
};

OPENDAW_PLUGIN(Dsp, INFO, PARAMS)
