// OTT-style multiband "over the top" compressor as a CLAP / WebCLAP plugin.
// 3 bands (LR4 crossovers), each with simultaneous downward + upward compression.
//
// Build native: any CLAP-capable toolchain. Build WCLAP: see build.sh (wasi-sdk).

#include <clap/clap.h>
#include <clap/ext/gui.h>
#include <clap/ext/draft/webview.h>
#include <clap/ext/draft/param-hovered.h>
#include <clap/ext/state.h>

#include <atomic>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <algorithm>

#define OTT_EXPORT __attribute__((visibility("default")))

#ifdef __EMSCRIPTEN__
#include <cstddef>
// the memory may grow: the host needs this symbol to exist (it does nothing here)
extern "C" void emscripten_notify_memory_growth(size_t) {}
#endif

// --- openDAW device panel (see open-webclap/docs/building-for-opendaw.md) ---
// The page is 480 x 176 logical px (openDAW's device panel is 176 px high); the window shows it zoomed.
#define OPENDAW_PLUGIN_FEATURE_DEVICE_PANEL "opendaw:device-panel"
#define OPENDAW_PLUGIN_FEATURE_DEVICE_PANEL_WIDTH "opendaw:device-panel-width:330"
#define OPENDAW_EXT_DEVICE_PANEL "opendaw.device-panel/1"
typedef struct opendaw_plugin_device_panel {
	int32_t (*get_uri)(const clap_plugin_t *plugin, char *uri, uint32_t capacity);
	bool (*get_width)(const clap_plugin_t *plugin, uint32_t height, uint32_t *width);
} opendaw_plugin_device_panel_t;

namespace {

constexpr double kPi = 3.14159265358979323846;

// ------------------------------------------------------------------ params
enum ParamId : clap_id {
	P_DEPTH = 0,   // 0..100 %
	P_TIME,        // 25..400 %   (scales attack/release)
	P_IN,          // dB
	P_OUT,         // dB
	P_LOW,         // dB
	P_MID,         // dB
	P_HIGH,        // dB
	P_MIX,         // 0..100 %
	P_UP,          // 0..100 %   upward compression amount (appended: keeps older ids stable)
	P_DOWN,        // 0..200 %   downward compression amount
	// per-band thresholds in dB: downward ("above") starts over it, upward ("below") works under it
	P_THR_LO_DOWN, P_THR_LO_UP, P_THR_MID_DOWN, P_THR_MID_UP, P_THR_HI_DOWN, P_THR_HI_UP,
	P_XO_LOW,      // Hz   crossover between the low and the mid band
	P_XO_HIGH,     // Hz   crossover between the mid and the high band
	P_COUNT
};

struct ParamDef {
	const char *name;
	double min, max, def;
	const char *unit;
};

const ParamDef kParams[P_COUNT] = {
	{"Depth",     0.0,   100.0, 100.0, "%"},
	{"Time",      25.0,  400.0, 100.0, "%"},
	{"In Gain",   -12.0, 12.0,  0.0,   "dB"},
	{"Out Gain",  -12.0, 12.0,  0.0,   "dB"},
	{"Low Gain",  -12.0, 12.0,  0.0,   "dB"},
	{"Mid Gain",  -12.0, 12.0,  0.0,   "dB"},
	{"High Gain", -12.0, 12.0,  0.0,   "dB"},
	{"Mix",       0.0,   100.0, 100.0, "%"},
	{"Upward",    0.0,   200.0, 100.0, "%"},
	{"Downward",  0.0,   200.0, 100.0, "%"},
	{"Low Downward Threshold",  -72.0, 0.0, -22.0, "dB"},
	{"Low Upward Threshold",    -72.0, 0.0, -42.0, "dB"},
	{"Mid Downward Threshold",  -72.0, 0.0, -24.0, "dB"},
	{"Mid Upward Threshold",    -72.0, 0.0, -44.0, "dB"},
	{"High Downward Threshold", -72.0, 0.0, -26.0, "dB"},
	{"High Upward Threshold",   -72.0, 0.0, -46.0, "dB"},
	{"Low/Mid Crossover",       40.0,  800.0,   88.3,   "Hz"},
	{"Mid/High Crossover",      1000.0, 12000.0, 2500.0, "Hz"},
};

// ------------------------------------------------------------------ DSP
inline float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }
inline float linToDb(float lin) { return 20.0f * std::log10(lin + 1e-9f); }

struct Biquad {
	double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
	double z1 = 0, z2 = 0;

	void setButterworth(bool highpass, double freq, double sr) {
		double w0 = 2.0 * kPi * freq / sr;
		double cw = std::cos(w0), sw = std::sin(w0);
		double q = 0.70710678118654752;
		double alpha = sw / (2.0 * q);
		double a0 = 1.0 + alpha;
		if (highpass) {
			b0 = (1.0 + cw) * 0.5 / a0;
			b1 = -(1.0 + cw) / a0;
			b2 = (1.0 + cw) * 0.5 / a0;
		} else {
			b0 = (1.0 - cw) * 0.5 / a0;
			b1 = (1.0 - cw) / a0;
			b2 = (1.0 - cw) * 0.5 / a0;
		}
		a1 = -2.0 * cw / a0;
		a2 = (1.0 - alpha) / a0;
	}
	inline float process(float x) {
		double y = b0 * x + z1;
		z1 = b1 * x - a1 * y + z2;
		z2 = b2 * x - a2 * y;
		return (float)y;
	}
	void reset() { z1 = z2 = 0; }
};

// Linkwitz-Riley 4th order = two cascaded Butterworth
struct LR4 {
	Biquad s1, s2;
	void set(bool hp, double f, double sr) { s1.setButterworth(hp, f, sr); s2.setButterworth(hp, f, sr); }
	inline float process(float x) { return s2.process(s1.process(x)); }
	void reset() { s1.reset(); s2.reset(); }
};

// Splits into low / mid / high with phase-aligned outputs
struct Crossover3 {
	LR4 lp1, hp1;      // split at f1
	LR4 lp2, hp2;      // split at f2 (on the high branch)
	LR4 apLp, apHp;    // allpass at f2 applied to low band (phase alignment)

	void set(double f1, double f2, double sr) {
		lp1.set(false, f1, sr); hp1.set(true, f1, sr);
		lp2.set(false, f2, sr); hp2.set(true, f2, sr);
		apLp.set(false, f2, sr); apHp.set(true, f2, sr);
	}
	inline void process(float x, float &lo, float &mid, float &hi) {
		float l = lp1.process(x);
		float rest = hp1.process(x);
		lo = apLp.process(l) + apHp.process(l);
		mid = lp2.process(rest);
		hi = hp2.process(rest);
	}
	void reset() { lp1.reset(); hp1.reset(); lp2.reset(); hp2.reset(); apLp.reset(); apHp.reset(); }
};

struct BandSettings {
	float attackMs, releaseMs;
	float downThrDb, upThrDb;
	float downRatio, upRatio;
	float maxBoostDb;
};

// Roughly the character of the well-known OTT preset: slow lows, fast highs.
const BandSettings kBands[3] = {
	{18.0f, 140.0f, -22.0f, -42.0f, 8.0f, 4.0f, 24.0f},
	{10.0f, 100.0f, -24.0f, -44.0f, 8.0f, 4.0f, 24.0f},
	{ 4.0f,  60.0f, -26.0f, -46.0f, 8.0f, 4.0f, 24.0f},
};

struct Plugin {
	clap_plugin_t plugin;
	const clap_host_t *host;

	double sr = 48000.0;
	double params[P_COUNT];

	Crossover3 xo[2];            // one per channel
	double curF1 = 0, curF2 = 0;   // crossover frequencies the filters are currently set to
	float env[3] = {0, 0, 0};    // linked (stereo) envelope per band, linear
	float gainDbSm[3] = {0, 0, 0};
	float inSm = 1, outSm = 1, mixSm = 1;
	float bandGainSm[3] = {1, 1, 1};

	// --- GUI plumbing ---
	const clap_host_params_t *hostParams = nullptr;
	const clap_host_webview_t *hostWebview = nullptr;
	const clap_host_state_t *hostState = nullptr;
	const clap_host_param_hovered_t *hostHovered = nullptr;
	uint32_t guiW = 660, guiH = 352;   // window = the 330 x 176 panel at 200 %
	std::atomic<bool> guiValueDirty[P_COUNT];   // GUI changed value -> tell host (audio thread flush)
	std::atomic<bool> guiBegin[P_COUNT];
	std::atomic<bool> guiEnd[P_COUNT];
	std::atomic<bool> uiDirty[P_COUNT];         // host changed value -> tell GUI (main thread)
	std::atomic<bool> uiOpen{false};
	std::atomic<float> meterGain[3];
	std::atomic<float> meterLevel[3];

	void hostHost_send(const char *buf, int n) {
		if (hostWebview && hostWebview->send && n > 0) hostWebview->send(host, buf, (uint32_t)n);
	}

	void setup() {
		curF1 = params[P_XO_LOW]; curF2 = params[P_XO_HIGH];
		for (int c = 0; c < 2; ++c) {
			xo[c].set(curF1, curF2, sr);
			xo[c].reset();
		}
		for (int b = 0; b < 3; ++b) { env[b] = 0; gainDbSm[b] = 0; bandGainSm[b] = 1; }
		inSm = dbToLin((float)params[P_IN]);
		outSm = dbToLin((float)params[P_OUT]);
		mixSm = (float)params[P_MIX] * 0.01f;
	}

	// static curve: gain in dB for a given band level in dB
	static float curve(const BandSettings &s, float levelDb, float depth, float up, float down) {
		float g = 0.0f;
		if (levelDb > s.downThrDb) {
			g -= (levelDb - s.downThrDb) * (1.0f - 1.0f / s.downRatio) * down;
		}
		if (levelDb < s.upThrDb) {
			float boost = (s.upThrDb - levelDb) * (1.0f - 1.0f / s.upRatio);
			boost = std::min(boost, s.maxBoostDb);
			// fade out the boost for near-silence so we don't amplify the noise floor
			float fade = (levelDb + 90.0f) / 30.0f;   // 0 at -90 dB, 1 at -60 dB
			fade = std::min(1.0f, std::max(0.0f, fade));
			fade = fade * fade * (3.0f - 2.0f * fade);
			g += boost * fade * up;
		}
		return g * depth;
	}

	void processBlock(const float *inL, const float *inR, float *outL, float *outR, uint32_t n) {
		const float depth = (float)params[P_DEPTH] * 0.01f;
		const float upAmt = (float)params[P_UP] * 0.01f;
		const float downAmt = (float)params[P_DOWN] * 0.01f;
		const float timeScale = (float)params[P_TIME] * 0.01f;
		const float inTarget = dbToLin((float)params[P_IN]);
		const float outTarget = dbToLin((float)params[P_OUT]);
		const float mixTarget = (float)params[P_MIX] * 0.01f;
		const float bandTarget[3] = {
			dbToLin((float)params[P_LOW]), dbToLin((float)params[P_MID]), dbToLin((float)params[P_HIGH])
		};

		// crossover frequencies: new coefficients, the filter states keep running
		if (params[P_XO_LOW] != curF1 || params[P_XO_HIGH] != curF2) {
			curF1 = params[P_XO_LOW]; curF2 = params[P_XO_HIGH];
			for (int c = 0; c < 2; ++c) xo[c].set(curF1, curF2, sr);
		}

		// per-band thresholds come from the parameters (the upward threshold can never lie above the downward one)
		BandSettings bs[3];
		for (int b = 0; b < 3; ++b) {
			bs[b] = kBands[b];
			bs[b].downThrDb = (float)params[P_THR_LO_DOWN + 2 * b];
			bs[b].upThrDb = std::min((float)params[P_THR_LO_UP + 2 * b], bs[b].downThrDb);
		}

		float atk[3], rel[3];
		for (int b = 0; b < 3; ++b) {
			atk[b] = 1.0f - std::exp(-1.0f / (float)(0.001 * kBands[b].attackMs * timeScale * sr));
			rel[b] = 1.0f - std::exp(-1.0f / (float)(0.001 * kBands[b].releaseMs * timeScale * sr));
		}
		const float smooth = 1.0f - std::exp(-1.0f / (float)(0.005 * sr)); // 5 ms param smoothing
		const float gSmooth = 1.0f - std::exp(-1.0f / (float)(0.0005 * sr)); // 0.5 ms gain smoothing

		for (uint32_t i = 0; i < n; ++i) {
			inSm += (inTarget - inSm) * smooth;
			outSm += (outTarget - outSm) * smooth;
			mixSm += (mixTarget - mixSm) * smooth;
			for (int b = 0; b < 3; ++b) bandGainSm[b] += (bandTarget[b] - bandGainSm[b]) * smooth;

			const float dryL = inL[i], dryR = inR[i];
			const float xl = dryL * inSm, xr = dryR * inSm;

			float lo[2], mid[2], hi[2];
			xo[0].process(xl, lo[0], mid[0], hi[0]);
			xo[1].process(xr, lo[1], mid[1], hi[1]);

			float *bands[3][2] = {{&lo[0], &lo[1]}, {&mid[0], &mid[1]}, {&hi[0], &hi[1]}};
			float outSample[2] = {0, 0};

			for (int b = 0; b < 3; ++b) {
				// linked stereo detector: peak of both channels
				float level = std::max(std::fabs(*bands[b][0]), std::fabs(*bands[b][1]));
				float coef = (level > env[b]) ? atk[b] : rel[b];
				env[b] += (level - env[b]) * coef;

				float gDb = curve(bs[b], linToDb(env[b]), depth, upAmt, downAmt);
				gainDbSm[b] += (gDb - gainDbSm[b]) * gSmooth;
				float g = dbToLin(gainDbSm[b]) * bandGainSm[b];

				outSample[0] += *bands[b][0] * g;
				outSample[1] += *bands[b][1] * g;
			}

			// gentle safety limiter so extreme settings can't blow up the output
			for (int c = 0; c < 2; ++c) {
				float y = outSample[c] * outSm;
				if (std::fabs(y) > 0.9f) {
					float s = y < 0 ? -1.0f : 1.0f;
					float a = std::fabs(y) - 0.9f;
					y = s * (0.9f + 0.1f * std::tanh(a * 10.0f));
				}
				outSample[c] = y;
			}

			outL[i] = dryL * (1.0f - mixSm) + outSample[0] * mixSm;
			outR[i] = dryR * (1.0f - mixSm) + outSample[1] * mixSm;
		}
		for (int b = 0; b < 3; ++b) {
			meterGain[b].store(gainDbSm[b], std::memory_order_relaxed);
			meterLevel[b].store(linToDb(env[b]), std::memory_order_relaxed);
		}
	}
};

inline Plugin *self(const clap_plugin_t *p) { return (Plugin *)p->plugin_data; }

// ------------------------------------------------------------------ params ext
uint32_t paramsCount(const clap_plugin_t *) { return P_COUNT; }

bool paramsGetInfo(const clap_plugin_t *, uint32_t i, clap_param_info_t *info) {
	if (i >= P_COUNT) return false;
	std::memset(info, 0, sizeof(*info));
	info->id = i;
	info->flags = CLAP_PARAM_IS_AUTOMATABLE;
	std::strncpy(info->name, kParams[i].name, CLAP_NAME_SIZE - 1);
	info->min_value = kParams[i].min;
	info->max_value = kParams[i].max;
	info->default_value = kParams[i].def;
	return true;
}

bool paramsGetValue(const clap_plugin_t *p, clap_id id, double *v) {
	if (id >= P_COUNT) return false;
	*v = self(p)->params[id];
	return true;
}

bool paramsValueToText(const clap_plugin_t *, clap_id id, double v, char *out, uint32_t size) {
	if (id >= P_COUNT) return false;
	std::snprintf(out, size, "%.1f %s", v, kParams[id].unit);
	return true;
}

bool paramsTextToValue(const clap_plugin_t *, clap_id id, const char *text, double *v) {
	if (id >= P_COUNT) return false;
	*v = std::atof(text);
	return true;
}

void applyParamEvent(Plugin *pl, const clap_event_header_t *h) {
	if (h->space_id != CLAP_CORE_EVENT_SPACE_ID || h->type != CLAP_EVENT_PARAM_VALUE) return;
	auto *ev = (const clap_event_param_value_t *)h;
	if (ev->param_id < P_COUNT) {
		pl->params[ev->param_id] =
			std::min(kParams[ev->param_id].max, std::max(kParams[ev->param_id].min, ev->value));
	}
}

// Send GUI-originated changes (and gestures) to the host. Called from process() and flush().
void flushGuiToHost(Plugin *pl, const clap_output_events_t *out) {
	if (!out) return;
	for (uint32_t i = 0; i < P_COUNT; ++i) {
		if (pl->guiBegin[i].exchange(false)) {
			clap_event_param_gesture_t g = {};
			g.header.size = sizeof(g); g.header.time = 0;
			g.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			g.header.type = CLAP_EVENT_PARAM_GESTURE_BEGIN;
			g.param_id = i;
			out->try_push(out, &g.header);
		}
		if (pl->guiValueDirty[i].exchange(false)) {
			clap_event_param_value_t ev = {};
			ev.header.size = sizeof(ev); ev.header.time = 0;
			ev.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			ev.header.type = CLAP_EVENT_PARAM_VALUE;
			ev.param_id = i;
			ev.cookie = nullptr;
			ev.note_id = -1; ev.port_index = -1; ev.channel = -1; ev.key = -1;
			ev.value = pl->params[i];
			out->try_push(out, &ev.header);
		}
		if (pl->guiEnd[i].exchange(false)) {
			clap_event_param_gesture_t g = {};
			g.header.size = sizeof(g); g.header.time = 0;
			g.header.space_id = CLAP_CORE_EVENT_SPACE_ID;
			g.header.type = CLAP_EVENT_PARAM_GESTURE_END;
			g.param_id = i;
			out->try_push(out, &g.header);
		}
	}
}

void paramsFlush(const clap_plugin_t *p, const clap_input_events_t *in, const clap_output_events_t *out) {
	Plugin *pl = self(p);
	for (uint32_t i = 0; i < in->size(in); ++i) applyParamEvent(pl, in->get(in, i));
	flushGuiToHost(pl, out);
}

const clap_plugin_params_t paramsExt = {
	paramsCount, paramsGetInfo, paramsGetValue, paramsValueToText, paramsTextToValue, paramsFlush
};

// ------------------------------------------------------------------ audio ports
uint32_t audioPortsCount(const clap_plugin_t *, bool) { return 1; }

bool audioPortsGet(const clap_plugin_t *, uint32_t index, bool is_input, clap_audio_port_info_t *info) {
	if (index != 0) return false;
	std::memset(info, 0, sizeof(*info));
	info->id = 0;
	std::strncpy(info->name, is_input ? "Input" : "Output", CLAP_NAME_SIZE - 1);
	info->flags = CLAP_AUDIO_PORT_IS_MAIN;
	info->channel_count = 2;
	info->port_type = CLAP_PORT_STEREO;
	info->in_place_pair = CLAP_INVALID_ID;
	return true;
}

const clap_plugin_audio_ports_t audioPortsExt = {audioPortsCount, audioPortsGet};

// ------------------------------------------------------------------ state
// The state holds NO parameter values. openDAW keeps every parameter in its own box (undo and automation live
// there) and writes the values into the plugin as events. Values inside the state would change with every
// automated block, and openDAW would save a new state (and an undo step) each time.
// Fixed layout: u32 version (2), u32 reserved. Version 1 states (which carried values) load too; their values
// are ignored because openDAW restores them from its parameter boxes.
bool stateSave(const clap_plugin_t *, const clap_ostream_t *stream) {
	const uint32_t words[2] = {2, 0};
	const uint8_t *buf = (const uint8_t *)words;
	int64_t total = sizeof(words), done = 0;
	while (done < total) {
		int64_t r = stream->write(stream, buf + done, total - done);
		if (r <= 0) return false;
		done += r;
	}
	return true;
}

bool stateLoad(const clap_plugin_t *, const clap_istream_t *stream) {
	uint32_t version = 0;
	if (stream->read(stream, &version, sizeof(version)) < (int64_t)sizeof(version)) return false;
	return version == 1 || version == 2;
}

const clap_plugin_state_t stateExt = {stateSave, stateLoad};

// ------------------------------------------------------------------ GUI (webview + openDAW device panel)
constexpr double kPanelW = 330.0, kPanelH = 176.0;
constexpr double kMinZoom = 1.0, kMaxZoom = 3.0;

bool guiIsApiSupported(const clap_plugin_t *, const char *api, bool) {
	return api && !std::strcmp(api, CLAP_WINDOW_API_WEBVIEW);
}
bool guiGetPreferredApi(const clap_plugin_t *, const char **api, bool *floating) {
	*api = CLAP_WINDOW_API_WEBVIEW; *floating = false; return true;
}
bool guiCreate(const clap_plugin_t *, const char *api, bool floating) { return guiIsApiSupported(nullptr, api, floating); }
void guiDestroy(const clap_plugin_t *p) { self(p)->uiOpen.store(false); }
bool guiSetScale(const clap_plugin_t *, double) { return false; }
bool guiGetSize(const clap_plugin_t *p, uint32_t *w, uint32_t *h) { *w = self(p)->guiW; *h = self(p)->guiH; return true; }
bool guiCanResize(const clap_plugin_t *) { return true; }
bool guiGetResizeHints(const clap_plugin_t *, clap_gui_resize_hints_t *hints) {
	hints->can_resize_horizontally = true;
	hints->can_resize_vertically = true;
	hints->preserve_aspect_ratio = true;
	hints->aspect_ratio_width = (uint32_t)kPanelW;
	hints->aspect_ratio_height = (uint32_t)kPanelH;
	return true;
}
bool guiAdjustSize(const clap_plugin_t *, uint32_t *w, uint32_t *h) {
	double wanted = std::fmin(*w / kPanelW, *h / kPanelH);
	double zoom = std::fmin(kMaxZoom, std::fmax(kMinZoom, wanted));
	*w = (uint32_t)std::lround(kPanelW * zoom);
	*h = (uint32_t)std::lround(kPanelH * zoom);
	return true;
}
bool guiSetSize(const clap_plugin_t *p, uint32_t w, uint32_t h) {
	guiAdjustSize(p, &w, &h);
	self(p)->guiW = w; self(p)->guiH = h;
	return true;
}
bool guiSetParent(const clap_plugin_t *, const clap_window_t *) { return true; }
bool guiSetTransient(const clap_plugin_t *, const clap_window_t *) { return false; }
void guiSuggestTitle(const clap_plugin_t *, const char *) {}
bool guiShow(const clap_plugin_t *) { return true; }
bool guiHide(const clap_plugin_t *) { return true; }

const clap_plugin_gui_t guiExt = {
	guiIsApiSupported, guiGetPreferredApi, guiCreate, guiDestroy, guiSetScale, guiGetSize,
	guiCanResize, guiGetResizeHints, guiAdjustSize, guiSetSize, guiSetParent, guiSetTransient,
	guiSuggestTitle, guiShow, guiHide
};

// The page lives in the bundle (index.html next to module.wasm); the host serves it.
int32_t wvGetUri(const clap_plugin_t *, char *uri, uint32_t cap) {
	static const char kUri[] = "/index.html";
	if (uri && cap > 0) std::snprintf(uri, cap, "%s", kUri);
	return (int32_t)sizeof(kUri);
}
bool wvGetResource(const clap_plugin_t *, const char *, char *, uint32_t, const clap_ostream_t *) { return false; }

bool panelGetWidth(const clap_plugin_t *, uint32_t height, uint32_t *width) {
	*width = (uint32_t)std::lround(height * kPanelW / kPanelH);
	return true;
}
const opendaw_plugin_device_panel_t devicePanelExt = {wvGetUri, panelGetWidth};

bool startsWith(const char *s, const char *prefix) { return !std::strncmp(s, prefix, std::strlen(prefix)); }

bool wvReceive(const clap_plugin_t *p, const void *buffer, uint32_t size) {
	Plugin *pl = self(p);
	char buf[160];
	if (size == 0 || size >= sizeof(buf)) return false;
	std::memcpy(buf, buffer, size);
	buf[size] = 0;

	if (startsWith(buf, "{\"t\":\"poll\"")) {
		// the page asks, the plugin answers: meters plus the current values (so host automation shows up)
		char out[480];
		int n = std::snprintf(out, sizeof(out),
			"{\"t\":\"m\",\"g\":[%.2f,%.2f,%.2f],\"l\":[%.1f,%.1f,%.1f],\"v\":[",
			pl->meterGain[0].load(), pl->meterGain[1].load(), pl->meterGain[2].load(),
			pl->meterLevel[0].load(), pl->meterLevel[1].load(), pl->meterLevel[2].load());
		for (int i = 0; i < P_COUNT; ++i)
			n += std::snprintf(out + n, sizeof(out) - n, "%s%.6g", i ? "," : "", pl->params[i]);
		n += std::snprintf(out + n, sizeof(out) - n, "]}");
		pl->hostHost_send(out, n);
		return true;
	}
	if (startsWith(buf, "{\"t\":\"set\"")) {
		unsigned id = 0; double v = 0;
		if (std::sscanf(buf, "{\"t\":\"set\",\"id\":%u,\"v\":%lf}", &id, &v) != 2 || id >= P_COUNT) return false;
		pl->params[id] = std::min(kParams[id].max, std::max(kParams[id].min, v));
		pl->guiValueDirty[id].store(true);
		if (pl->hostParams && pl->hostParams->request_flush) pl->hostParams->request_flush(pl->host);
		return true;
	}
	if (startsWith(buf, "{\"t\":\"g\"")) {
		unsigned id = 0, b = 0;
		if (std::sscanf(buf, "{\"t\":\"g\",\"id\":%u,\"b\":%u}", &id, &b) != 2 || id >= P_COUNT) return false;
		(b ? pl->guiBegin[id] : pl->guiEnd[id]).store(true);
		if (pl->hostParams && pl->hostParams->request_flush) pl->hostParams->request_flush(pl->host);
		return true;
	}
	if (startsWith(buf, "{\"t\":\"hov\"")) {
		int id = -1;
		if (std::sscanf(buf, "{\"t\":\"hov\",\"id\":%d}", &id) != 1) return false;
		if (pl->hostHovered && pl->hostHovered->update)
			pl->hostHovered->update(pl->host, (id >= 0 && id < P_COUNT) ? (clap_id)id : CLAP_INVALID_ID);
		return true;
	}
	if (startsWith(buf, "{\"t\":\"hello\"")) {
		pl->uiOpen.store(true);
		char out[400];
		int n = std::snprintf(out, sizeof(out), "{\"t\":\"all\",\"v\":[");
		for (int i = 0; i < P_COUNT; ++i)
			n += std::snprintf(out + n, sizeof(out) - n, "%s%.6g", i ? "," : "", pl->params[i]);
		n += std::snprintf(out + n, sizeof(out) - n, "]}");
		pl->hostHost_send(out, n);
		return true;
	}
	return false;
}

const clap_plugin_webview_t webviewExt = {wvGetUri, wvGetResource, wvReceive};

// ------------------------------------------------------------------ plugin
bool pInit(const clap_plugin_t *p) {
	Plugin *pl = self(p);
	if (pl->host && pl->host->get_extension) {
		pl->hostParams = (const clap_host_params_t *)pl->host->get_extension(pl->host, CLAP_EXT_PARAMS);
		pl->hostWebview = (const clap_host_webview_t *)pl->host->get_extension(pl->host, CLAP_EXT_WEBVIEW);
		pl->hostState = (const clap_host_state_t *)pl->host->get_extension(pl->host, CLAP_EXT_STATE);
		pl->hostHovered = (const clap_host_param_hovered_t *)pl->host->get_extension(pl->host, CLAP_EXT_PARAM_HOVERED);
	}
	return true;
}
void pDestroy(const clap_plugin_t *p) { delete self(p); }

bool pActivate(const clap_plugin_t *p, double sampleRate, uint32_t, uint32_t) {
	Plugin *pl = self(p);
	pl->sr = sampleRate;
	pl->setup();
	return true;
}
void pDeactivate(const clap_plugin_t *) {}
bool pStart(const clap_plugin_t *) { return true; }
void pStop(const clap_plugin_t *) {}
void pReset(const clap_plugin_t *p) { self(p)->setup(); }

clap_process_status pProcess(const clap_plugin_t *p, const clap_process_t *proc) {
	Plugin *pl = self(p);
	if (proc->audio_inputs_count < 1 || proc->audio_outputs_count < 1) return CLAP_PROCESS_ERROR;

	const clap_audio_buffer_t &in = proc->audio_inputs[0];
	const clap_audio_buffer_t &out = proc->audio_outputs[0];
	if (!in.data32 || !out.data32 || in.channel_count < 1 || out.channel_count < 1) return CLAP_PROCESS_ERROR;

	flushGuiToHost(pl, proc->out_events);

	const uint32_t frames = proc->frames_count;
	const uint32_t nev = proc->in_events ? proc->in_events->size(proc->in_events) : 0;

	const float *inL = in.data32[0];
	const float *inR = in.channel_count > 1 ? in.data32[1] : in.data32[0];
	float *outL = out.data32[0];
	float *outR = out.channel_count > 1 ? out.data32[1] : out.data32[0];

	// process in chunks split at parameter events (sample-accurate-ish automation)
	uint32_t pos = 0, ev = 0;
	while (pos < frames) {
		while (ev < nev) {
			const clap_event_header_t *h = proc->in_events->get(proc->in_events, ev);
			if (h->time > pos) break;
			applyParamEvent(pl, h);
			++ev;
		}
		uint32_t next = frames;
		if (ev < nev) next = std::min(next, proc->in_events->get(proc->in_events, ev)->time);
		if (next <= pos) next = frames;

		// in-place safe: copy inputs to temp only if aliasing; DSP reads sample i before writing i.
		pl->processBlock(inL + pos, inR + pos, outL + pos, outR + pos, next - pos);
		pos = next;
	}
	return CLAP_PROCESS_CONTINUE;
}

const void *pGetExtension(const clap_plugin_t *, const char *id) {
	if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &paramsExt;
	if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &audioPortsExt;
	if (!std::strcmp(id, CLAP_EXT_STATE)) return &stateExt;
	if (!std::strcmp(id, CLAP_EXT_GUI)) return &guiExt;
	if (!std::strcmp(id, CLAP_EXT_WEBVIEW)) return &webviewExt;
	if (!std::strcmp(id, OPENDAW_EXT_DEVICE_PANEL)) return &devicePanelExt;
	return nullptr;
}

void pOnMainThread(const clap_plugin_t *) {}

const char *const kFeatures[] = {
	CLAP_PLUGIN_FEATURE_AUDIO_EFFECT, CLAP_PLUGIN_FEATURE_COMPRESSOR, CLAP_PLUGIN_FEATURE_STEREO,
	OPENDAW_PLUGIN_FEATURE_DEVICE_PANEL, OPENDAW_PLUGIN_FEATURE_DEVICE_PANEL_WIDTH, nullptr
};

const clap_plugin_descriptor_t kDescriptor = {
	CLAP_VERSION_INIT,
	"io.github.beatmaxprediction.ott3r",
	"OTT3R",
	"BeatMax_Prediction",
	"",
	"",
	"",
	"0.5.4",
	"3-band upward/downward compressor in the style of the OTT preset",
	kFeatures
};

// ------------------------------------------------------------------ factory
uint32_t factoryCount(const clap_plugin_factory_t *) { return 1; }
const clap_plugin_descriptor_t *factoryDesc(const clap_plugin_factory_t *, uint32_t i) {
	return i == 0 ? &kDescriptor : nullptr;
}
const clap_plugin_t *factoryCreate(const clap_plugin_factory_t *, const clap_host_t *host, const char *id) {
	if (std::strcmp(id, kDescriptor.id)) return nullptr;
	Plugin *pl = new Plugin();
	pl->host = host;
	for (int i = 0; i < P_COUNT; ++i) {
		pl->params[i] = kParams[i].def;
		pl->guiValueDirty[i] = false; pl->guiBegin[i] = false; pl->guiEnd[i] = false; pl->uiDirty[i] = false;
	}
	for (int b = 0; b < 3; ++b) { pl->meterGain[b] = 0.0f; pl->meterLevel[b] = -90.0f; }
	pl->plugin = {
		&kDescriptor, pl, pInit, pDestroy, pActivate, pDeactivate, pStart, pStop, pReset,
		pProcess, pGetExtension, pOnMainThread
	};
	pl->setup();
	return &pl->plugin;
}
const clap_plugin_factory_t kFactory = {factoryCount, factoryDesc, factoryCreate};

bool entryInit(const char *) { return true; }
void entryDeinit() {}
const void *entryGetFactory(const char *id) {
	return std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? nullptr : &kFactory;
}

} // namespace

extern "C" OTT_EXPORT const clap_plugin_entry_t clap_entry = {
	CLAP_VERSION_INIT, entryInit, entryDeinit, entryGetFactory
};
