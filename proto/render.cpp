// Offline renderer: runs the real Oneiroi Filter/Resonator/Echo/Ambience
// classes plus the prototype alternatives over a stereo float32 input.
// usage: render in=x.f32 out=y.f32 [key=value ...]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include <map>
#include <chrono>
#include <xmmintrin.h>
#include <pmmintrin.h>
#include "basicmaths.h"
#include "Patch.h"
#include "Commons.h"
#include "TapTempo.h"
#include "Ambience.h"
#include "Echo.h"
#include "Filter.h"
#include "Resonator.h"
#include "FilterAlt.h"
#include "ResonatorAlt.h"
#include "MemoryBuffer.hpp"
#include "FastPowTable.h"
#include "FastLogTable.h"
AudioBuffer::~AudioBuffer(){}
AudioBuffer* AudioBuffer::create(int channels, int samples){ return new ManagedMemoryBuffer(channels, samples); }
void AudioBuffer::destroy(AudioBuffer* buffer){ delete buffer; }
void assert_failed(const char* msg, const char* location, int line){ fprintf(stderr, "assert %s %s:%d\n", msg, location, line); abort(); }

// "0.3" or "0.1:0.9:0.1" = piecewise-linear automation across the render.
struct Auto {
  std::vector<float> pts;
  Auto(const std::string& s = "0") { size_t p = 0; while (true) { size_t q = s.find(':', p); pts.push_back(atof(s.substr(p, q - p).c_str())); if (q == std::string::npos) break; p = q + 1; } }
  float at(float t) const { if (pts.size() == 1) return pts[0]; float x = t * (pts.size() - 1); int i = (int)x; if (i >= (int)pts.size() - 1) return pts.back(); float f = x - i; return pts[i] + (pts[i + 1] - pts[i]) * f; }
};

int main(int argc, char** argv){
  _MM_SET_FLUSH_ZERO_MODE(_MM_FLUSH_ZERO_ON); _MM_SET_DENORMALS_ZERO_MODE(_MM_DENORMALS_ZERO_ON); // like Cortex-M7 FTZ
  std::map<std::string, std::string> a;
  for (int i = 1; i < argc; i++){ std::string s = argv[i]; size_t e = s.find('='); a[s.substr(0, e)] = s.substr(e + 1); }
  auto get = [&](const char* k, const char* d){ return a.count(k) ? a[k] : std::string(d); };
  fast_log_set_table(fast_log_table, fast_log_table_size); fast_pow_set_table(fast_pow_table, fast_pow_table_size);

  FILE* f = fopen(get("in", "").c_str(), "rb"); if (!f){ perror("in"); return 1; }
  std::vector<float> inbuf; { float tmp[4096]; size_t n; while ((n = fread(tmp, 4, 4096, f)) > 0) inbuf.insert(inbuf.end(), tmp, tmp + n); } fclose(f);
  size_t frames = inbuf.size() / 2;

  PatchCtrls c; memset(&c, 0, sizeof(c));
  c.filterFamily = atof(get("family", "0").c_str()) > 0.5f; c.resonatorType = atof(get("rtype", "0").c_str()); PatchCvs v; memset(&v, 0, sizeof(v)); PatchState s; memset(&s, 0, sizeof(s));
  s.sampleRate = 48000; s.blockRate = 1500; s.blockSize = 32; s.startupPhase = STARTUP_DONE;
  s.tempo = TapTempo::create(s.blockRate, kLooperChannelBufferLength); s.tempo->setFrequency(kInternalClockFreq);
  s.clockSamples = s.tempo->getPeriodInSamples(); s.clockSource = CLOCK_SOURCE_INTERNAL;

  std::string ft = get("filter", "none"), rt = get("reso", "none");
  Auto cut(get("cut", "0.5")), res(get("res", "0.3")), tune(get("tune", "0.5")), fb(get("fb", "0.5"));
  // Integrated firmware switches: family=0 SVF / 1 formant, rtype=0 comb / 1 modal (automatable).
  Auto family(get("family", "0")), rtype(get("rtype", "0"));
  c.filterMode = atof(get("fmode", "0").c_str());
  c.filterVol = atof(get("fvol", "1").c_str());
  c.resonatorVol = atof(get("rvol", "1").c_str());
  c.resonatorDissonance = atof(get("diss", "0").c_str());
  bool echoOn = get("echo", "0") == "1", ambOn = get("amb", "0") == "1";
  c.echoVol = atof(get("echovol", "0.5").c_str()); c.echoRepeats = 0.55f; c.echoDensity = 0.45f; c.echoFilter = 0.5f;
  c.ambienceVol = atof(get("ambvol", "0.5").c_str()); c.ambienceDecay = 0.55f; c.ambienceSpacetime = 0.6f; c.ambienceAutoPan = 0.f;

  Filter* svf = ft == "svf" ? Filter::create(&c, &v, &s) : nullptr;
  FilterBlockBase* fa = nullptr;
  if (ft == "ladder") fa = new LadderFilter(&c, &v, &s);
  else if (ft == "formant") fa = new FormantFilter(&c, &v, &s);
  else if (ft == "notch" || ft == "peak") { auto* x = new SvfExtra(&c, &v, &s); x->peak = ft == "peak"; fa = x; }
  Resonator* ks = rt == "ks" ? Resonator::create(&c, &v, &s) : nullptr;
  ResoBlockBase* ra = nullptr;
  if (rt == "modal") ra = new ModalResonator(&c, &v, &s);
  else if (rt == "strings") ra = new SympatheticStrings(&c, &v, &s);
  Echo* echo = echoOn ? Echo::create(&c, &v, &s) : nullptr;
  Ambience* amb = ambOn ? Ambience::create(&c, &v, &s) : nullptr;
  StereoDcBlockingFilter* outDc = StereoDcBlockingFilter::create();

  AudioBuffer* b = AudioBuffer::create(2, 32);
  std::vector<float> out(frames * 2);
  double tFilter = 0, tReso = 0;
  size_t blocks = frames / 32;
  for (size_t blk = 0; blk < blocks; blk++){
    float t = (float)blk / blocks;
    c.filterCutoff = cut.at(t); c.filterResonance = res.at(t);
    c.resonatorTune = tune.at(t); c.resonatorFeedback = fb.at(t);
    c.filterFamily = family.at(t) > 0.5f ? 1.f : 0.f; c.resonatorType = rtype.at(t);
    for (int ch = 0; ch < 2; ch++) for (int i = 0; i < 32; i++) b->getSamples(ch)[i] = inbuf[(blk * 32 + i) * 2 + ch] * kSourcesMakeupGain;
    auto t0 = std::chrono::steady_clock::now();
    if (svf) svf->process(*b, *b); else if (fa) fa->process(*b, *b);
    auto t1 = std::chrono::steady_clock::now();
    if (ks) ks->process(*b, *b); else if (ra) ra->process(*b, *b);
    auto t2 = std::chrono::steady_clock::now();
    tFilter += std::chrono::duration<double>(t1 - t0).count(); tReso += std::chrono::duration<double>(t2 - t1).count();
    if (echo) echo->process(*b, *b);
    if (amb) amb->process(*b, *b);
    outDc->process(*b, *b);
    for (int ch = 0; ch < 2; ch++) for (int i = 0; i < 32; i++) out[(blk * 32 + i) * 2 + ch] = SoftLimit(b->getSamples(ch)[i] * kOutputMakeupGain);
  }
  f = fopen(get("out", "").c_str(), "wb"); fwrite(out.data(), 4, out.size(), f); fclose(f);
  printf("{\"filter_ns_per_sample\": %.1f, \"reso_ns_per_sample\": %.1f}\n", tFilter * 1e9 / (blocks * 32), tReso * 1e9 / (blocks * 32));
  return 0;
}
