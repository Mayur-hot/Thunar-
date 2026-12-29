#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <atomic>
#include <thread>

extern "C" {
typedef float LADSPA_Data;
typedef int LADSPA_Properties;
typedef int LADSPA_PortDescriptor;
typedef struct { int HintDescriptor; LADSPA_Data LowerBound; LADSPA_Data UpperBound; } LADSPA_PortRangeHint;
typedef void* LADSPA_Handle;
typedef struct _LADSPA_Descriptor {
	unsigned long UniqueID; const char* Label; LADSPA_Properties Properties;
	const char* Name; const char* Maker; const char* Copyright; unsigned long PortCount;
	const LADSPA_PortDescriptor* PortDescriptors; const char* const* PortNames;
	const LADSPA_PortRangeHint* PortRangeHints; void* ImplementationData;
	LADSPA_Handle (*instantiate)(const struct _LADSPA_Descriptor*, unsigned long);
	void (*connect_port)(LADSPA_Handle, unsigned long, LADSPA_Data*);
	void (*activate)(LADSPA_Handle);
	void (*run)(LADSPA_Handle, unsigned long);
	void (*run_adding)(LADSPA_Handle, unsigned long);
	void (*set_run_adding_gain)(LADSPA_Handle, LADSPA_Data);
	void (*deactivate)(LADSPA_Handle);
	void (*cleanup)(LADSPA_Handle);
} LADSPA_Descriptor;
}

struct Biquad {
	double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0;
	void set_peaking(double fs, double f0, double q, double db_gain) {
		if (fs <= 0.0 || f0 >= 0.46 * fs || std::fabs(db_gain) < 0.01) {
			b0 = 1.0; b1 = b2 = a1 = a2 = 0.0; return;
		}
		double A = std::pow(10.0, db_gain / 40.0), w0 = 2.0 * M_PI * f0 / fs;
		double alpha = std::sin(w0) / (2.0 * q), cosw = std::cos(w0), a0 = 1.0 + alpha / A;
		b0 = (1.0 + alpha * A) / a0; b1 = (-2.0 * cosw) / a0; b2 = (1.0 - alpha * A) / a0;
		a1 = (-2.0 * cosw) / a0; a2 = (1.0 - alpha / A) / a0;
	}
	inline float tick(float in) {
		double out = b0 * in + z1;
		z1 = b1 * in - a1 * out + z2; z2 = b2 * in - a2 * out;
		if (std::fabs(z1) < 1e-25) z1 = 0.0;
		if (std::fabs(z2) < 1e-25) z2 = 0.0;
		return static_cast<float>(out);
	}
};

#define TPP_LADSPA_PLUGIN 1
#include "eq_dsp_service.hpp"

static void fft_radix2(std::vector<float>& re, std::vector<float>& im, bool inv) {
	size_t n = re.size();
	for (size_t i = 1, j = 0; i < n; ++i) {
		size_t bit = n >> 1;
		for (; j & bit; bit >>= 1) j ^= bit;
		j ^= bit;
		if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
	}
	for (size_t len = 2; len <= n; len <<= 1) {
		double ang = 2.0 * M_PI / static_cast<double>(len) * (inv ? 1.0 : -1.0);
		float wr_s = static_cast<float>(std::cos(ang)), wi_s = static_cast<float>(std::sin(ang));
		for (size_t i = 0; i < n; i += len) {
			float wr = 1.0f, wi = 0.0f;
			for (size_t j = 0; j < len / 2; ++j) {
				float ur = re[i + j], ui = im[i + j];
				float vr = re[i + j + len / 2] * wr - im[i + j + len / 2] * wi;
				float vi = re[i + j + len / 2] * wi + im[i + j + len / 2] * wr;
				re[i + j] = ur + vr; im[i + j] = ui + vi;
				re[i + j + len / 2] = ur - vr; im[i + j + len / 2] = ui - vi;
				float nr = wr * wr_s - wi * wi_s; wi = wr * wi_s + wi * wr_s; wr = nr;
			}
		}
	}
	if (inv) { float sc = 1.0f / static_cast<float>(n); for (size_t i = 0; i < n; ++i) { re[i] *= sc; im[i] *= sc; } }
}

struct FftConvolver {
	static constexpr size_t kPart = 1024, kFft = 2048, kMaxParts = 32;
	size_t n_parts = 0, pos = 0, slot = 0; bool ready = false, true_stereo = false;
	// Matrices: 0=LL, 1=RR, 2=LR (L->R), 3=RL (R->L)
	std::vector<float> ir_re[4][kMaxParts], ir_im[4][kMaxParts];
	std::vector<float> fdl_re[2][kMaxParts], fdl_im[2][kMaxParts];
	std::vector<float> in_buf[2], out_buf[2], overlap[2], work_re, work_im, acc_re, acc_im;

	void clear() {
		ready = false; true_stereo = false; n_parts = 0;
		for (int c = 0; c < 4; ++c)
			for (size_t pt = 0; pt < kMaxParts; ++pt) {
				std::vector<float>().swap(ir_re[c][pt]);
				std::vector<float>().swap(ir_im[c][pt]);
			}
		for (int c = 0; c < 2; ++c)
			for (size_t pt = 0; pt < kMaxParts; ++pt) {
				std::vector<float>().swap(fdl_re[c][pt]);
				std::vector<float>().swap(fdl_im[c][pt]);
			}
	}

	bool load_wav(const char* path) {
		clear();
		std::ifstream f(path ? path : "", std::ios::binary); char hdr[12];
		if (!f || !f.read(hdr, 12) || std::memcmp(hdr, "RIFF", 4) != 0 || std::memcmp(hdr + 8, "WAVE", 4) != 0) return false;
		uint16_t fmt_tag = 0, ch = 0, bps = 0; std::vector<float> raw_ch[4];
		while (f) {
			char cid[4]; uint32_t csz = 0;
			if (!f.read(cid, 4) || !f.read(reinterpret_cast<char*>(&csz), 4)) break;
			if (std::memcmp(cid, "fmt ", 4) == 0 && csz >= 16) {
				std::vector<uint8_t> fb(csz); f.read(reinterpret_cast<char*>(fb.data()), csz);
				fmt_tag = fb[0] | (fb[1] << 8); ch = fb[2] | (fb[3] << 8); bps = fb[14] | (fb[15] << 8);
				if (fmt_tag == 0xFFFE && csz >= 26) fmt_tag = fb[24] | (fb[25] << 8);
			} else if (std::memcmp(cid, "data", 4) == 0 && ch > 0 && bps > 0) {
				size_t b_smp = bps / 8, frames = std::min<size_t>(kPart * kMaxParts, csz / (b_smp * ch));
				std::vector<uint8_t> raw(frames * b_smp * ch); f.read(reinterpret_cast<char*>(raw.data()), raw.size());
				uint16_t use_ch = std::min<uint16_t>(ch, 4);
				for (uint16_t c = 0; c < use_ch; ++c) raw_ch[c].resize(frames);
				for (size_t i = 0; i < frames; ++i) {
					for (uint16_t c = 0; c < use_ch; ++c) {
						const uint8_t* ptr = raw.data() + (i * ch + c) * b_smp; float v = 0.0f;
						if (fmt_tag == 3 && bps == 32) std::memcpy(&v, ptr, 4);
						else if (fmt_tag == 1 && bps == 16) { int16_t s = ptr[0] | (ptr[1] << 8); v = s / 32768.0f; }
						else if (fmt_tag == 1 && bps == 24) { int32_t s = (ptr[0] << 8) | (ptr[1] << 16) | (ptr[2] << 24); v = s / 2147483648.0f; }
						else if (fmt_tag == 1 && bps == 32) { int32_t s; std::memcpy(&s, ptr, 4); v = s / 2147483648.0f; }
						raw_ch[c][i] = v;
					}
				}
				break;
			} else f.seekg(csz + (csz & 1), std::ios::cur);
		}
		if (raw_ch[0].empty()) return false;
		// Map WAV channels to [LL, RR, LR, RL]
		std::vector<float> taps[4];
		int n_mat = 2;
		if (ch >= 4 && !raw_ch[3].empty()) {
			true_stereo = true; n_mat = 4;
			taps[0] = std::move(raw_ch[0]); // LL
			taps[1] = std::move(raw_ch[3]); // RR
			taps[2] = std::move(raw_ch[1]); // LR
			taps[3] = std::move(raw_ch[2]); // RL
		} else if (ch >= 2 && !raw_ch[1].empty()) {
			taps[0] = std::move(raw_ch[0]); // LL
			taps[1] = std::move(raw_ch[1]); // RR
		} else {
			taps[0] = raw_ch[0];
			taps[1] = std::move(raw_ch[0]);
		}
		const float lead_thr = std::pow(10.0f, -80.0f / 20.0f), trail_thr = std::pow(10.0f, -100.0f / 20.0f);
		size_t s0 = 0, e0 = taps[0].size();
		auto max_tap = [&](size_t idx) {
			float m = 0.0f;
			for (int c = 0; c < n_mat; ++c) m = std::max(m, std::fabs(taps[c][idx]));
			return m;
		};
		while (s0 + 1 < e0 && max_tap(s0) < lead_thr) ++s0;
		while (e0 > s0 + 1 && max_tap(e0 - 1) < trail_thr) --e0;
		for (int c = 0; c < n_mat; ++c) taps[c] = std::vector<float>(taps[c].begin() + s0, taps[c].begin() + e0);
		if (taps[0].empty()) return false;
		n_parts = std::min<size_t>(kMaxParts, (taps[0].size() + kPart - 1) / kPart);
		if (n_parts == 0) return false;
		double sum_sq = 0.0;
		for (int c = 0; c < n_mat; ++c) {
			for (size_t i = 0; i < taps[c].size(); ++i) sum_sq += static_cast<double>(taps[c][i]) * taps[c][i];
			for (size_t pt = 0; pt < n_parts; ++pt) {
				ir_re[c][pt].assign(kFft, 0.0f); ir_im[c][pt].assign(kFft, 0.0f);
				size_t off = pt * kPart, cnt = std::min<size_t>(kPart, taps[c].size() - off);
				for (size_t i = 0; i < cnt; ++i) ir_re[c][pt][i] = taps[c][off + i];
				fft_radix2(ir_re[c][pt], ir_im[c][pt], false);
			}
		}
		float norm = static_cast<float>(1.25 / std::sqrt(std::max(1e-6, sum_sq * 0.5)));
		for (int c = 0; c < n_mat; ++c)
			for (size_t pt = 0; pt < n_parts; ++pt)
				for (size_t k = 0; k < kFft; ++k) { ir_re[c][pt][k] *= norm; ir_im[c][pt][k] *= norm; }
		for (int c = 0; c < 2; ++c) {
			for (size_t pt = 0; pt < n_parts; ++pt) { fdl_re[c][pt].assign(kFft, 0.0f); fdl_im[c][pt].assign(kFft, 0.0f); }
			in_buf[c].assign(kPart, 0.0f); out_buf[c].assign(kPart, 0.0f); overlap[c].assign(kPart, 0.0f);
		}
		work_re.assign(kFft, 0.0f); work_im.assign(kFft, 0.0f); acc_re.assign(kFft, 0.0f); acc_im.assign(kFft, 0.0f);
		pos = 0; slot = 0; return ready = true;
	}

	inline void process_sample(float& l, float& r) {
		if (!ready) return;
		in_buf[0][pos] = l; in_buf[1][pos] = r;
		l = out_buf[0][pos]; r = out_buf[1][pos];
		if (++pos >= kPart) {
			pos = 0; slot = (slot + kMaxParts - 1) % kMaxParts;
			for (int c = 0; c < 2; ++c) {
				std::fill(work_re.begin(), work_re.end(), 0.0f); std::fill(work_im.begin(), work_im.end(), 0.0f);
				for (size_t i = 0; i < kPart; ++i) work_re[i] = in_buf[c][i];
				fft_radix2(work_re, work_im, false);
				fdl_re[c][slot] = work_re; fdl_im[c][slot] = work_im;
			}
			for (int out_c = 0; out_c < 2; ++out_c) {
				std::fill(acc_re.begin(), acc_re.end(), 0.0f); std::fill(acc_im.begin(), acc_im.end(), 0.0f);
				int direct_m = out_c; // 0=LL, 1=RR
				int cross_m = (out_c == 0) ? 3 : 2; // 3=RL (R->L), 2=LR (L->R)
				int cross_in = 1 - out_c;
				for (size_t pt = 0; pt < n_parts; ++pt) {
					size_t idx = (slot + pt) % kMaxParts;
					for (size_t k = 0; k < kFft; ++k) {
						acc_re[k] += fdl_re[out_c][idx][k] * ir_re[direct_m][pt][k] - fdl_im[out_c][idx][k] * ir_im[direct_m][pt][k];
						acc_im[k] += fdl_re[out_c][idx][k] * ir_im[direct_m][pt][k] + fdl_im[out_c][idx][k] * ir_re[direct_m][pt][k];
						if (true_stereo) {
							acc_re[k] += fdl_re[cross_in][idx][k] * ir_re[cross_m][pt][k] - fdl_im[cross_in][idx][k] * ir_im[cross_m][pt][k];
							acc_im[k] += fdl_re[cross_in][idx][k] * ir_im[cross_m][pt][k] + fdl_im[cross_in][idx][k] * ir_re[cross_m][pt][k];
						}
					}
				}
				fft_radix2(acc_re, acc_im, true);
				for (size_t i = 0; i < kPart; ++i) { out_buf[out_c][i] = acc_re[i] + overlap[out_c][i]; overlap[out_c][i] = acc_re[i + kPart]; }
			}
		}
	}
};

struct StftDenoiser {
	static constexpr size_t kN = 2048, kHalf = kN / 2 + 1, kHop = kN / 4;
	bool active = false;
	double sr = 48000.0, a_snr = 0.97, pnsaf = 0.1;
	double xt[2][kHalf], xu[2][kHalf];
	float win[kN], in_ring[2][kN], ola[2][kN];
	std::vector<float> re, im;
	size_t hop_pos = 0;

	static double exp_half_e1(double x) {
		if (x < 1e-4) return 23.70698;
		if (x > 7.0) return 1.0;
		double e1;
		if (x <= 1.0) {
			double term = 1.0, sum = 0.0;
			for (int k = 1; k <= 24; ++k) { term *= -x / k; sum += term / k; }
			e1 = -0.57721566490153286 - std::log(x) - sum;
		} else {
			double b = x + 1.0, c = 1e30, d = 1.0 / b, h = d;
			for (int i = 1; i <= 32; ++i) {
				double a = -static_cast<double>(i * i);
				b += 2.0; d = a * d + b; if (std::fabs(d) < 1e-30) d = 1e-30;
				c = b + a / c; if (std::fabs(c) < 1e-30) c = 1e-30;
				d = 1.0 / d; double del = d * c; h *= del;
				if (std::fabs(del - 1.0) < 1e-10) break;
			}
			e1 = h * std::exp(-x);
		}
		return std::exp(0.5 * e1);
	}

	void init(double sample_rate) {
		sr = (sample_rate > 0.0) ? sample_rate : 48000.0;
		double tinc = (static_cast<double>(kN) / 2.0) / sr;
		pnsaf = std::exp(-tinc / 0.01);
		a_snr = std::exp(-tinc / 0.9);
		for (size_t i = 0; i < kN; ++i) win[i] = 0.5f * (1.0f - std::cos(2.0f * static_cast<float>(M_PI) * i / kN));
		re.assign(kN, 0.0f); im.assign(kN, 0.0f);
		reset();
	}

	void reset() {
		hop_pos = 0;
		for (int c = 0; c < 2; ++c) {
			for (size_t i = 0; i < kHalf; ++i) { xt[c][i] = 0.5; xu[c][i] = 1.0; }
			std::memset(in_ring[c], 0, sizeof(in_ring[c]));
			std::memset(ola[c], 0, sizeof(ola[c]));
		}
	}

	inline void process_sample(float& l, float& r) {
		if (!active) return;
		in_ring[0][kN - kHop + hop_pos] = l;
		in_ring[1][kN - kHop + hop_pos] = r;
		l = ola[0][hop_pos];
		r = ola[1][hop_pos];
		if (++hop_pos >= kHop) {
			hop_pos = 0;
			for (int c = 0; c < 2; ++c) {
				for (size_t i = 0; i < kN; ++i) { re[i] = in_ring[c][i] * win[i]; im[i] = 0.0f; }
				fft_radix2(re, im, false);
				for (size_t k = 0; k < kHalf; ++k) {
					double sig_ps = static_cast<double>(re[k]) * re[k] + static_cast<double>(im[k]) * im[k];
					double rc = -0.969346583 * sig_ps / xt[c][k];
					double alpha = (rc < -9.9) ? 1.0 : ((rc > -1e-4) ? 0.0297446 : std::exp(rc));
					if (alpha > pnsaf) alpha = pnsaf;
					double pn = (1.0 - alpha) * sig_ps + alpha * xt[c][k];
					xt[c][k] = 0.95 * xt[c][k] + 0.015 * pn;
					double coh = sig_ps / std::max(1e-24, xt[c][k]);
					double im_coh = a_snr * xu[c][k] + (1.0 - a_snr) * std::max(coh - 1.0, 0.0);
					double g = 0.0;
					if (im_coh >= 1e-12 && coh >= 1e-12) {
						im_coh = im_coh / (1.0 + im_coh);
						g = std::clamp(im_coh * exp_half_e1(im_coh * coh), 0.05, 1.0);
					}
					xu[c][k] = coh * (g * g);
					float gf = static_cast<float>(g);
					re[k] *= gf; im[k] *= gf;
					if (k > 0 && k < kN / 2) { re[kN - k] *= gf; im[kN - k] *= gf; }
				}
				fft_radix2(re, im, true);
				std::memmove(in_ring[c], in_ring[c] + kHop, (kN - kHop) * sizeof(float));
				std::memmove(ola[c], ola[c] + kHop, (kN - kHop) * sizeof(float));
				std::memset(ola[c] + kN - kHop, 0, kHop * sizeof(float));
				// WOLA normalization for 75% overlap Hann window (sum of w^2 = 1.5)
				for (size_t i = 0; i < kN; ++i) ola[c][i] += re[i] * win[i] * (2.0f / 3.0f);
			}
		}
	}
};

struct AsyncDspPayload {
	std::vector<Biquad> vdc_l, vdc_r;
	FftConvolver conv;
};

struct EqInst {
	double sr = 48000.0; LADSPA_Data *in_l = nullptr, *in_r = nullptr, *out_l = nullptr, *out_r = nullptr, *ctrl[11] = {nullptr}, *latency_port = nullptr;
	Biquad flt_l[10], flt_r[10]; std::vector<Biquad> vdc_l, vdc_r; FftConvolver conv; StftDenoiser denoiser;
	float last_vals[11] = {999.0f}; float cur_pre_lin = 1.0f, cur_gl_lin = 1.0f, cur_gr_lin = 1.0f; uint32_t last_dsp_gen = 0; EqShm* shm = nullptr;
	std::atomic<AsyncDspPayload*> pending_dsp{nullptr};
	std::atomic<AsyncDspPayload*> retire_dsp{nullptr};
	std::atomic<bool> loading_dsp{false};
};

static void load_vdc_file(const char* path, double sr, std::vector<Biquad>& vl, std::vector<Biquad>& vr) {
	vl.clear(); vr.clear(); std::ifstream f(path ? path : ""); if (!f) return;
	std::string h1 = (std::abs(sr - 44100.0) < 500.0) ? "SR_44100:" : "SR_48000:", h2 = (h1 == "SR_44100:") ? "SR_48000:" : "SR_44100:";
	auto parse = [&](const std::string& hdr) -> bool {
		f.clear(); f.seekg(0); std::string ln; bool in_s = false;
		while (std::getline(f, ln)) {
			while (!ln.empty() && (ln.back() == '\r' || ln.back() == '\n' || ln.back() == ' ')) ln.pop_back();
			if (ln.rfind("SR_", 0) == 0) { if (in_s) break; if (ln.rfind(hdr, 0) == 0) { in_s = true; ln = ln.substr(hdr.size()); } else continue; }
			if (!in_s || ln.empty()) continue;
			for (char& ch : ln) if (ch == ',') ch = ' ';
			std::istringstream iss(ln); double c[5];
			while (iss >> c[0] >> c[1] >> c[2] >> c[3] >> c[4]) { Biquad bq{c[0], c[1], c[2], -c[3], -c[4], 0.0, 0.0}; vl.push_back(bq); vr.push_back(bq); if (vl.size() >= 64) return true; }
		}
		return !vl.empty();
	};
	if (!parse(h1)) parse(h2);
}

static inline void tick_biquad_chain(Biquad* fl, Biquad* fr, size_t n, float& l, float& r) { for (size_t i = 0; i < n; ++i) { l = fl[i].tick(l); r = fr[i].tick(r); } }

static LADSPA_Handle eq_instantiate(const LADSPA_Descriptor*, unsigned long sr) {
	auto* st = new EqInst(); st->sr = (sr > 0) ? static_cast<double>(sr) : 48000.0; st->denoiser.init(st->sr);
	st->shm = tpp_open_eq_shm(false);
	return st;
}
static void eq_connect_port(LADSPA_Handle inst, unsigned long port, LADSPA_Data* loc) {
	auto* st = static_cast<EqInst*>(inst);
	if (port == 0) st->in_l = loc; else if (port == 1) st->in_r = loc; else if (port == 2) st->out_l = loc; else if (port == 3) st->out_r = loc; else if (port >= 4 && port < 15) st->ctrl[port - 4] = loc; else if (port == 15) st->latency_port = loc;
}
static void eq_run(LADSPA_Handle inst, unsigned long n) {
	auto* st = static_cast<EqInst*>(inst); if (!st->in_l || !st->out_l) return;
	if (!st->shm) {
		st->shm = tpp_open_eq_shm(false);
	}
	if (AsyncDspPayload* ready_p = st->pending_dsp.exchange(nullptr)) {
		std::swap(st->vdc_l, ready_p->vdc_l); std::swap(st->vdc_r, ready_p->vdc_r);
		std::swap(st->conv, ready_p->conv);
		AsyncDspPayload* prev = st->retire_dsp.exchange(ready_p);
		if (prev) std::thread([prev]() { delete prev; }).detach();
	}
	static constexpr double kFreqs[10] = {60.0, 170.0, 310.0, 600.0, 1000.0, 3000.0, 6000.0, 12000.0, 14000.0, 16000.0};
	float vals[11] = {0.0f};
	if (st->shm && __atomic_load_n(&st->shm->magic, __ATOMIC_ACQUIRE) == TPP_EQ_SHM_MAGIC) {
		if (st->shm->eq_on) { vals[0] = st->shm->pre; for (int i = 0; i < 10; ++i) vals[i + 1] = st->shm->bands[i]; }
		bool want_dn = (st->shm->denoise_on != 0);
		if (want_dn && !st->denoiser.active) st->denoiser.reset();
		st->denoiser.active = want_dn;
		uint32_t cur_dsp_gen = __atomic_load_n(&st->shm->dsp_gen, __ATOMIC_ACQUIRE);
		if (cur_dsp_gen != st->last_dsp_gen && !st->loading_dsp.exchange(true)) {
			st->last_dsp_gen = cur_dsp_gen;
			bool v_on = (st->shm->vdc_on != 0), i_on = (st->shm->irs_on != 0);
			std::string vp(st->shm->vdc_path, strnlen(st->shm->vdc_path, sizeof(st->shm->vdc_path)));
			std::string ip(st->shm->irs_path, strnlen(st->shm->irs_path, sizeof(st->shm->irs_path)));
			double sr = st->sr;
			std::thread([st, v_on, i_on, vp, ip, sr]() {
				auto* pl = new AsyncDspPayload();
				if (v_on) load_vdc_file(vp.c_str(), sr, pl->vdc_l, pl->vdc_r);
				if (i_on) pl->conv.load_wav(ip.c_str());
				if (AsyncDspPayload* old = st->pending_dsp.exchange(pl)) delete old;
				st->loading_dsp.store(false, std::memory_order_release);
			}).detach();
		}
	}
	bool dirty = false; for (int i = 0; i < 11; ++i) if (std::fabs(vals[i] - st->last_vals[i]) > 0.01f) dirty = true;
	if (dirty) {
		for (int i = 0; i < 11; ++i) st->last_vals[i] = vals[i];
		for (int b = 0; b < 10; ++b) { st->flt_l[b].set_peaking(st->sr, kFreqs[b], 1.41, vals[b + 1]); st->flt_r[b].set_peaking(st->sr, kFreqs[b], 1.41, vals[b + 1]); }
	}
	bool ok_shm = (st->shm && st->shm->magic == TPP_EQ_SHM_MAGIC);
	float target_pre = std::pow(10.0f, vals[0] / 20.0f), target_gl = (ok_shm && !st->shm->mute_l) ? std::pow(10.0f, st->shm->gain_l / 20.0f) : (ok_shm && st->shm->mute_l ? 0.0f : 1.0f), target_gr = (ok_shm && !st->shm->mute_r) ? std::pow(10.0f, st->shm->gain_r / 20.0f) : (ok_shm && st->shm->mute_r ? 0.0f : 1.0f);
	size_t n_vdc = st->vdc_l.size(); bool mono = (ok_shm && st->shm->mono_on != 0);
	for (unsigned long s = 0; s < n; ++s) {
		st->cur_pre_lin += 0.005f * (target_pre - st->cur_pre_lin);
		st->cur_gl_lin += 0.005f * (target_gl - st->cur_gl_lin);
		st->cur_gr_lin += 0.005f * (target_gr - st->cur_gr_lin);
		float l = st->in_l[s] * st->cur_pre_lin * st->cur_gl_lin, r = (st->in_r ? st->in_r[s] : st->in_l[s]) * st->cur_pre_lin * st->cur_gr_lin;
		if (ok_shm && st->shm->swap_lr) std::swap(l, r);
		if (mono) { float m = 0.5f * (l + r); l = m; r = m; }
		tick_biquad_chain(st->flt_l, st->flt_r, 10, l, r);
		if (n_vdc > 0) tick_biquad_chain(st->vdc_l.data(), st->vdc_r.data(), n_vdc, l, r);
		st->conv.process_sample(l, r);
		st->denoiser.process_sample(l, r);
		if (!std::isfinite(l)) l = 0.0f;
		if (!std::isfinite(r)) r = 0.0f;
		st->out_l[s] = std::clamp(l, -1.0f, 1.0f); if (st->out_r) st->out_r[s] = std::clamp(r, -1.0f, 1.0f);
	}
	if (st->latency_port) *st->latency_port = static_cast<LADSPA_Data>((st->conv.ready ? FftConvolver::kPart : 0) + (st->denoiser.active ? StftDenoiser::kN : 0));
}
static void eq_cleanup(LADSPA_Handle inst) { auto* st = static_cast<EqInst*>(inst); while (st->loading_dsp.load()) usleep(1000); delete st->pending_dsp.exchange(nullptr); delete st->retire_dsp.exchange(nullptr); if (st->shm) munmap(st->shm, sizeof(EqShm)); delete st; }
static const LADSPA_PortDescriptor kPortDesc[16] = { 1|8, 1|8, 2|8, 2|8, 1|2, 1|2, 1|2, 1|2, 1|2, 1|2, 1|2, 1|2, 1|2, 1|2, 1|2, 2|2 };
static const char* const kPortNames[16] = { "Input L","Input R","Output L","Output R","Preamp","60Hz","170Hz","310Hz","600Hz","1kHz","3kHz","6kHz","12kHz","14kHz","16kHz","latency" };
static const LADSPA_PortRangeHint kHints[16] = { {0,0,0},{0,0,0},{0,0,0},{0,0,0},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{3,-12,12},{0,0,0} };
static const LADSPA_Descriptor kDesc = { 0x54504551UL,"tpp_eq",4,"Thunar++ 10-Band Equalizer & DSP","Thunar++","GPL-2.0",16,kPortDesc,kPortNames,kHints,nullptr,eq_instantiate,eq_connect_port,nullptr,eq_run,nullptr,nullptr,nullptr,eq_cleanup };
extern "C" __attribute__((visibility("default"))) const LADSPA_Descriptor* ladspa_descriptor(unsigned long i) { return (i == 0) ? &kDesc : nullptr; }
