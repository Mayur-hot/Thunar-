#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

extern "C" {
typedef float LADSPA_Data;
typedef int LADSPA_Properties;
typedef int LADSPA_PortDescriptor;
typedef struct { int HintDescriptor; LADSPA_Data LowerBound; LADSPA_Data UpperBound; } LADSPA_PortRangeHint;
typedef void* LADSPA_Handle;

typedef struct _LADSPA_Descriptor {
	unsigned long UniqueID;
	const char* Label;
	LADSPA_Properties Properties;
	const char* Name;
	const char* Maker;
	const char* Copyright;
	unsigned long PortCount;
	const LADSPA_PortDescriptor* PortDescriptors;
	const char* const* PortNames;
	const LADSPA_PortRangeHint* PortRangeHints;
	void* ImplementationData;
	LADSPA_Handle (*instantiate)(const struct _LADSPA_Descriptor* Descriptor, unsigned long SampleRate);
	void (*connect_port)(LADSPA_Handle Instance, unsigned long Port, LADSPA_Data* DataLocation);
	void (*activate)(LADSPA_Handle Instance);
	void (*run)(LADSPA_Handle Instance, unsigned long SampleCount);
	void (*run_adding)(LADSPA_Handle Instance, unsigned long SampleCount);
	void (*set_run_adding_gain)(LADSPA_Handle Instance, LADSPA_Data Gain);
	void (*deactivate)(LADSPA_Handle Instance);
	void (*cleanup)(LADSPA_Handle Instance);
} LADSPA_Descriptor;
}

struct Biquad {
	double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
	double z1 = 0.0, z2 = 0.0;
	void set_peaking(double fs, double f0, double q, double db_gain) {
		double A = std::pow(10.0, db_gain / 40.0);
		double w0 = 2.0 * M_PI * f0 / fs;
		double alpha = std::sin(w0) / (2.0 * q);
		double cosw = std::cos(w0);
		double a0 = 1.0 + alpha / A;
		b0 = (1.0 + alpha * A) / a0;
		b1 = (-2.0 * cosw) / a0;
		b2 = (1.0 - alpha * A) / a0;
		a1 = (-2.0 * cosw) / a0;
		a2 = (1.0 - alpha / A) / a0;
	}
	inline float tick(float in) {
		double out = b0 * in + z1;
		z1 = b1 * in - a1 * out + z2;
		z2 = b2 * in - a2 * out;
		return static_cast<float>(out);
	}
};

struct EqShm {
	uint32_t magic;
	uint32_t gen;
	float pre;
	float bands[10];
};

struct EqInst {
	double sr = 48000.0;
	LADSPA_Data *in_l = nullptr, *in_r = nullptr, *out_l = nullptr, *out_r = nullptr;
	LADSPA_Data* ctrl[11] = {nullptr};
	Biquad flt_l[10], flt_r[10];
	float last_vals[11] = {999.0f};
	uint32_t last_gen = 0;
	EqShm* shm = nullptr;
};

static LADSPA_Handle eq_instantiate(const LADSPA_Descriptor*, unsigned long sr) {
	auto* st = new EqInst();
	st->sr = (sr > 0) ? static_cast<double>(sr) : 48000.0;
	char path[96];
	std::snprintf(path, sizeof(path), "/dev/shm/tpp_eq_%u.bin", static_cast<unsigned>(getuid()));
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		void* p = mmap(nullptr, sizeof(EqShm), PROT_READ, MAP_SHARED, fd, 0);
		if (p != MAP_FAILED) st->shm = static_cast<EqShm*>(p);
		close(fd);
	}
	return st;
}

static void eq_connect_port(LADSPA_Handle inst, unsigned long port, LADSPA_Data* loc) {
	auto* st = static_cast<EqInst*>(inst);
	if (port == 0) st->in_l = loc;
	else if (port == 1) st->in_r = loc;
	else if (port == 2) st->out_l = loc;
	else if (port == 3) st->out_r = loc;
	else if (port >= 4 && port < 15) st->ctrl[port - 4] = loc;
}

static void eq_run(LADSPA_Handle inst, unsigned long n) {
	auto* st = static_cast<EqInst*>(inst);
	if (!st->in_l || !st->out_l) return;
	static constexpr double kFreqs[10] = {60.0, 170.0, 310.0, 600.0, 1000.0, 3000.0, 6000.0, 12000.0, 14000.0, 16000.0};
	float vals[11] = {0.0f};
	bool use_shm = (st->shm && st->shm->magic == 0x54504551u);
	if (use_shm) {
		vals[0] = st->shm->pre;
		for (int i = 0; i < 10; ++i) vals[i + 1] = st->shm->bands[i];
	} else {
		for (int i = 0; i < 11; ++i) vals[i] = st->ctrl[i] ? *st->ctrl[i] : 0.0f;
	}
	bool dirty = false;
	for (int i = 0; i < 11; ++i) if (std::fabs(vals[i] - st->last_vals[i]) > 0.01f) dirty = true;
	if (dirty) {
		for (int i = 0; i < 11; ++i) st->last_vals[i] = vals[i];
		for (int b = 0; b < 10; ++b) {
			st->flt_l[b].set_peaking(st->sr, kFreqs[b], 1.41, vals[b + 1]);
			st->flt_r[b].set_peaking(st->sr, kFreqs[b], 1.41, vals[b + 1]);
		}
	}
	float pre_lin = std::pow(10.0f, vals[0] / 20.0f);
	for (unsigned long s = 0; s < n; ++s) {
		float l = st->in_l[s] * pre_lin;
		float r = (st->in_r ? st->in_r[s] : st->in_l[s]) * pre_lin;
		for (int b = 0; b < 10; ++b) { l = st->flt_l[b].tick(l); r = st->flt_r[b].tick(r); }
		st->out_l[s] = l;
		if (st->out_r) st->out_r[s] = r;
	}
}

static void eq_cleanup(LADSPA_Handle inst) {
	auto* st = static_cast<EqInst*>(inst);
	if (st->shm) munmap(st->shm, sizeof(EqShm));
	delete st;
}

static const LADSPA_PortDescriptor kPortDesc[15] = {
	1 | 8, 1 | 8, 2 | 8, 2 | 8,
	1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2, 1 | 2
};
static const char* const kPortNames[15] = {
	"Input L", "Input R", "Output L", "Output R",
	"Preamp", "60Hz", "170Hz", "310Hz", "600Hz", "1kHz", "3kHz", "6kHz", "12kHz", "14kHz", "16kHz"
};
static const LADSPA_PortRangeHint kHints[15] = {
	{0,0,0}, {0,0,0}, {0,0,0}, {0,0,0},
	{3, -12.0f, 12.0f}, {3, -12.0f, 12.0f}, {3, -12.0f, 12.0f}, {3, -12.0f, 12.0f},
	{3, -12.0f, 12.0f}, {3, -12.0f, 12.0f}, {3, -12.0f, 12.0f}, {3, -12.0f, 12.0f},
	{3, -12.0f, 12.0f}, {3, -12.0f, 12.0f}, {3, -12.0f, 12.0f}
};
static const LADSPA_Descriptor kDesc = {
	0x54504551UL, "tpp_eq", 4, "Thunar++ 10-Band Equalizer", "Thunar++", "GPL-2.0",
	15, kPortDesc, kPortNames, kHints, nullptr,
	eq_instantiate, eq_connect_port, nullptr, eq_run, nullptr, nullptr, nullptr, eq_cleanup
};

extern "C" __attribute__((visibility("default"))) const LADSPA_Descriptor* ladspa_descriptor(unsigned long i) {
	return (i == 0) ? &kDesc : nullptr;
}
