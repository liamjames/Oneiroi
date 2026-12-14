#pragma once
/**
 * Prototype alternative resonators for Oneiroi, shaped like Resonator
 * (same PatchCtrls fields: tune, feedback, dissonance, resonatorVol).
 *
 *  - ModalResonator      : 12 two-pole modes per channel. DISSONANCE morphs
 *                          the partial ratios harmonic -> stiff string -> free
 *                          bar (bell/marimba-like). FEEDBACK sets decay time
 *                          (80 ms .. ~12 s, near-infinite at the top).
 *                          No delay memory at all.
 *  - SympatheticStrings  : six plucked-string loops tuned to a chord on the
 *                          TUNE note. DISSONANCE steps through five chords
 *                          (octave+fifth, major, minor 7, quartal, cluster).
 *                          FEEDBACK sets ring time. Delay memory 6 x 2400
 *                          floats (57.6 KB), similar to the current 3 poles.
 *
 * Pitch mapping copies the current Resonator's pole 0, so the TUNE knob lands
 * on the same notes whichever type is selected.
 */
#include "Commons.h"
#include "EnvFollower.h"
#include "DcBlockingFilter.h"

class ResoBlockBase
{
protected:
    PatchCtrls* patchCtrls_;
    PatchCvs* patchCvs_;
    PatchState* patchState_;
    EnvFollower* ef_[2];
    float sr_;

    float ReadTune()
    {
        return Modulate(patchCtrls_->resonatorTune, patchCtrls_->resonatorTuneModAmount, patchState_->modValue, patchCtrls_->resonatorTuneCvAmount, patchCvs_->resonatorTune, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters);
    }
    float ReadFeedback()
    {
        return Clamp(Modulate(patchCtrls_->resonatorFeedback, patchCtrls_->resonatorFeedbackModAmount, patchState_->modValue, patchCtrls_->resonatorFeedbackCvAmount, patchCvs_->resonatorFeedback, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters));
    }
    // Same note as the current Resonator's main pole.
    float BaseFreq(float tune, float diss)
    {
        float top = Map(diss, 0.f, 1.f, 24.f, 16.f);
        float semis = Map(Clamp(tune), 0.f, 1.f, -24.f, top);
        float ms = Db2A(semis * -0.5f + 17.667f);
        return 1000.f / ms;
    }
public:
    ResoBlockBase(PatchCtrls* c, PatchCvs* v, PatchState* s) : patchCtrls_(c), patchCvs_(v), patchState_(s)
    {
        sr_ = s->sampleRate;
        for (int i = 0; i < 2; i++) ef_[i] = EnvFollower::create();
    }
    virtual ~ResoBlockBase() { for (int i = 0; i < 2; i++) EnvFollower::destroy(ef_[i]); }
    virtual void process(AudioBuffer &input, AudioBuffer &output) = 0;
};

// ----------------------------------------------------------------- Modal ---
class ModalResonator : public ResoBlockBase
{
    static const int kModes = 12;
    float a1_[2][kModes], a2_[2][kModes], g_[2][kModes];
    float y1_[2][kModes], y2_[2][kModes], x1_[2], x2_[2];
    float amp_;
public:
    ModalResonator(PatchCtrls* c, PatchCvs* v, PatchState* s) : ResoBlockBase(c, v, s)
    {
        memset(y1_, 0, sizeof(y1_)); memset(y2_, 0, sizeof(y2_));
        memset(x1_, 0, sizeof(x1_)); memset(x2_, 0, sizeof(x2_));
        memset(a1_, 0, sizeof(a1_)); memset(a2_, 0, sizeof(a2_)); memset(g_, 0, sizeof(g_));
        amp_ = 1.f;
    }

    static float Ratio(int n, float diss)
    {
        // n is 1-based
        static const float bar[kModes] = { 1.f, 2.756f, 5.404f, 8.933f, 13.344f, 18.64f, 24.81f, 31.87f, 39.81f, 48.6f, 58.3f, 68.9f };
        float harm = (float)n;
        float stiff = n * sqrtf(1.f + 0.012f * n * n) / sqrtf(1.012f);
        if (diss < 0.5f)
        {
            float t = diss * 2.f;
            return expf(logf(harm) * (1.f - t) + logf(stiff) * t);
        }
        float t = (diss - 0.5f) * 2.f;
        return expf(logf(stiff) * (1.f - t) + logf(bar[n - 1]) * t);
    }

    void Update(float f0, float fb, float diss)
    {
        // Decay: 80 ms .. 12 s, ~60 s in the "infinite" zone.
        float t60 = fb > kResoInfiniteFeedbackThreshold ? 60.f : 0.08f * powf(150.f, fb);
        static const float pick[2] = { 0.13f, 0.29f }; // "pickup" positions L/R
        for (int ch = 0; ch < 2; ch++)
        {
            for (int n = 1; n <= kModes; n++)
            {
                int m = n - 1;
                float detune = ch == 0 ? 1.f : 1.f + 0.004f * diss * n;
                float f = f0 * Ratio(n, diss) * detune;
                if (f > 0.45f * sr_) { g_[ch][m] = 0; a1_[ch][m] = 0; a2_[ch][m] = 0; continue; }
                float tn = t60 / (1.f + f * (1.f / 3000.f)); // highs die faster
                float r = expf(-6.9078f / (tn * sr_));
                float w = 2.f * M_PI * f / sr_;
                a1_[ch][m] = 2.f * r * cosf(w);
                a2_[ch][m] = r * r;
                float w8 = fabsf(sinf(M_PI * n * pick[ch])) * 0.8f + 0.2f;
                float fall = powf((float)n, -0.6f);
                // Constant output power for noise-like input, whatever the decay.
                g_[ch][m] = sqrtf(1.f - r * r) * w8 * fall;
            }
        }
        amp_ = Map(fb, 0.f, 1.f, 0.2f, 0.1f);
    }

    void process(AudioBuffer &input, AudioBuffer &output) override
    {
        float diss = patchCtrls_->resonatorDissonance;
        float fb = ReadFeedback();
        Update(BaseFreq(ReadTune(), diss), fb, diss);
        size_t size = output.getSize();
        for (int ch = 0; ch < 2; ch++)
        {
            float* in = input.getSamples(ch);
            float* out = output.getSamples(ch);
            for (size_t i = 0; i < size; i++)
            {
                float x = Clamp(in[i], -3.f, 3.f);
                float e = x - x2_[ch];
                x2_[ch] = x1_[ch]; x1_[ch] = x;
                float y = 0;
                for (int m = 0; m < kModes; m++)
                {
                    float v = g_[ch][m] * e + a1_[ch][m] * y1_[ch][m] - a2_[ch][m] * y2_[ch][m];
                    y2_[ch][m] = y1_[ch][m];
                    y1_[ch][m] = v;
                    y += v;
                }
                y = HardClip(y * amp_, 2.f);
                y *= 1.f - ef_[ch]->process(y);
                out[i] = CheapEqualPowerCrossFade(x, y * kResoMakeupGain, patchCtrls_->resonatorVol, 1.4f);
            }
        }
    }
};

// ---------------------------------------------------- Sympathetic strings ---
class SympatheticStrings : public ResoBlockBase
{
    static const int kStrings = 6;
    static const int kSize = kResoBufferSize;
    float* line_[kStrings];
    int w_;
    float lp_[kStrings], delay_[kStrings], gain_[kStrings], damp_, amp_;
    bool infinite_;
    DcBlockingFilter* dc_[kStrings];
    EnvFollower* sef_[kStrings];
    int chord_;
public:
    SympatheticStrings(PatchCtrls* c, PatchCvs* v, PatchState* s) : ResoBlockBase(c, v, s)
    {
        for (int k = 0; k < kStrings; k++)
        {
            line_[k] = new float[kSize]();
            lp_[k] = 0; delay_[k] = 100.f; gain_[k] = 0.9f;
            dc_[k] = DcBlockingFilter::create();
            sef_[k] = EnvFollower::create();
        }
        w_ = 0; damp_ = 0.5f; amp_ = 1.f; infinite_ = false; chord_ = 0;
    }
    ~SympatheticStrings()
    {
        for (int k = 0; k < kStrings; k++) { delete[] line_[k]; DcBlockingFilter::destroy(dc_[k]); EnvFollower::destroy(sef_[k]); }
    }

    void process(AudioBuffer &input, AudioBuffer &output) override
    {
        // DISSONANCE picks the chord the strings are tuned to (semitones).
        static const float chords[5][kStrings] = {
            { 0, 7, 12, 19, 24, 31 },   // octaves + fifths
            { 0, 4, 7, 12, 16, 19 },    // major
            { 0, 3, 7, 10, 12, 15 },    // minor 7
            { 0, 5, 10, 15, 17, 22 },   // quartal
            { 0, 1, 6, 11, 13, 18 },    // cluster / tritones
        };
        float diss = patchCtrls_->resonatorDissonance;
        // Small hysteresis so the chord doesn't flicker between slots.
        float pos = Clamp(diss) * 4.999f;
        if (fabsf(pos - (chord_ + 0.5f)) > 0.6f) chord_ = (int)pos;
        float fb = ReadFeedback();
        // Tune on the same base note as the current Resonator, but ignore the
        // dissonance-dependent range so the chord root doesn't move.
        float f0 = BaseFreq(ReadTune(), 0.f);
        float t60 = fb > kResoInfiniteFeedbackThreshold ? 60.f : 0.25f * powf(48.f, fb);
        infinite_ = fb > kResoInfiniteFeedbackThreshold;
        float fc = Map(fb, 0.f, 1.f, 3000.f, 9000.f);
        damp_ = 1.f - expf(-2.f * M_PI * fc / sr_);
        amp_ = Map(fb, 0.f, 1.f, 0.55f, 0.27f);
        for (int k = 0; k < kStrings; k++)
        {
            float f = f0 * powf(2.f, chords[chord_][k] / 12.f);
            while (f > 1500.f) f *= 0.5f;
            float w = 2.f * M_PI * f / sr_;
            float b = 1.f - damp_;
            float lpDelay = atan2f(b * sinf(w), 1.f - b * cosf(w)) / w;
            delay_[k] = Clamp(sr_ / f - lpDelay - 1.f, 2.f, kSize - 2.f);
            gain_[k] = powf(10.f, -3.f * (sr_ / f) / (t60 * sr_));
        }

        size_t size = output.getSize();
        float* inL = input.getSamples(LEFT_CHANNEL);
        float* inR = input.getSamples(RIGHT_CHANNEL);
        float* outL = output.getSamples(LEFT_CHANNEL);
        float* outR = output.getSamples(RIGHT_CHANNEL);
        for (size_t i = 0; i < size; i++)
        {
            float l = Clamp(inL[i], -3.f, 3.f), r = Clamp(inR[i], -3.f, 3.f);
            if (++w_ >= kSize) w_ = 0;
            float sumL = 0, sumR = 0;
            for (int k = 0; k < kStrings; k++)
            {
                float d = delay_[k];
                int di = (int)d; float fr = d - di;
                int r0 = w_ - 1 - di; if (r0 < 0) r0 += kSize;
                int r1 = r0 - 1; if (r1 < 0) r1 += kSize;
                float y = line_[k][r0] + (line_[k][r1] - line_[k][r0]) * fr;
                lp_[k] += (y - lp_[k]) * damp_;
                float loop = lp_[k] * gain_[k];
                // Even strings hear mostly the left input, odd ones the right.
                float x = (k & 1) ? r * 0.8f + l * 0.2f : l * 0.8f + r * 0.2f;
                float mix = HardClip(dc_[k]->process(x * 0.5f + loop));
                if (infinite_) mix *= kResoInfiniteFeedbackLevel - sef_[k]->process(mix);
                line_[k][w_] = mix;
                if (k & 1) { sumR += loop; sumL += loop * 0.3f; } else { sumL += loop; sumR += loop * 0.3f; }
            }
            sumL *= amp_; sumR *= amp_;
            sumL *= 1.f - ef_[0]->process(sumL);
            sumR *= 1.f - ef_[1]->process(sumR);
            outL[i] = CheapEqualPowerCrossFade(l, sumL * kResoMakeupGain, patchCtrls_->resonatorVol, 1.4f);
            outR[i] = CheapEqualPowerCrossFade(r, sumR * kResoMakeupGain, patchCtrls_->resonatorVol, 1.4f);
        }
    }
};
