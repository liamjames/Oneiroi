#pragma once
/**
 * Prototype alternative filter families for Oneiroi.
 * Drop-in shaped like Filter (same PatchCtrls fields, same gain staging and
 * filterVol dry/wet), so the firmware can hold one of each and switch live.
 *
 *  - LadderFilter : 4-pole zero-delay-feedback transistor-ladder model with a
 *                   saturating feedback path. Mode knob picks LP24/LP12/BP/HP24
 *                   (pole mixing), so the existing 4 mode slots are reused.
 *  - FormantFilter: 3 parallel bandpass SVFs morphing through vowels with the
 *                   cutoff knob. Mode knob = formant shift (small/normal/large/huge).
 *  - SvfExtra     : the current Cytomic SVF in notch and peak configurations
 *                   (near-free option to add to the existing family).
 */
#include "Commons.h"
#include "StateVariableFilter.h"
#include "EnvFollower.h"
#include "DcBlockingFilter.h"

// ---------------------------------------------------------------- Ladder ---
class LadderCore
{
public:
    void Init(float sr) { pioversr_ = M_PI / sr; for (int i = 0; i < 4; i++) s_[i] = 0; G_ = 0.5f; k_ = 0; }
    void Set(float fc, float k)
    {
        float g = tanf(pioversr_ * fc);
        G_ = g / (1.f + g);
        k_ = k;
    }
    // mode 0 LP24, 1 LP12, 2 BP24, 3 HP24
    float Process(float x, int mode)
    {
        const float G = G_, iG = 1.f - G;
        float S = G * G * G * iG * s_[0] + G * G * iG * s_[1] + G * iG * s_[2] + iG * s_[3];
        float G4 = G * G * G * G;
        // Passband gain compensation so resonance doesn't thin out the low end.
        float in = x * (1.f + 0.6f * k_);
        float u = (in - k_ * S) / (1.f + k_ * G4);
        // Saturating ladder input (transistor-ish), kept in the solved loop.
        u = SoftClip(u * 2.f) * 0.5f;
        float y[4];
        float v = u;
        for (int i = 0; i < 4; i++)
        {
            float t = (v - s_[i]) * G;
            y[i] = t + s_[i];
            s_[i] = y[i] + t;
            v = y[i];
        }
        switch (mode)
        {
        case 1: return y[1];
        case 2: return 4.f * (y[1] - 2.f * y[2] + y[3]);
        case 3: return u - 4.f * y[0] + 6.f * y[1] - 4.f * y[2] + y[3];
        default: return y[3];
        }
    }
private:
    float s_[4], G_, k_, pioversr_;
};

class FilterBlockBase
{
protected:
    PatchCtrls* patchCtrls_;
    PatchCvs* patchCvs_;
    PatchState* patchState_;
    EnvFollower* ef_[2];
    int mode_;
    float resoValue_;

    float ReadCutoff()
    {
        return Modulate(patchCtrls_->filterCutoff, patchCtrls_->filterCutoffModAmount, patchState_->modValue, patchCtrls_->filterCutoffCvAmount, patchCvs_->filterCutoff, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters);
    }
    float ReadReso()
    {
        return Clamp(Modulate(patchCtrls_->filterResonance, patchCtrls_->filterResonanceModAmount, patchState_->modValue, patchCtrls_->filterResonanceCvAmount, patchCvs_->filterResonance, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters));
    }
    void ReadMode()
    {
        float v = patchCtrls_->filterMode;
        mode_ = v >= 0.75f ? 3 : v >= 0.5f ? 2 : v >= 0.25f ? 1 : 0;
    }
public:
    FilterBlockBase(PatchCtrls* c, PatchCvs* v, PatchState* s) : patchCtrls_(c), patchCvs_(v), patchState_(s)
    {
        for (int i = 0; i < 2; i++) ef_[i] = EnvFollower::create();
        mode_ = 0; resoValue_ = 0;
    }
    virtual ~FilterBlockBase() { for (int i = 0; i < 2; i++) EnvFollower::destroy(ef_[i]); }
    virtual void process(AudioBuffer &input, AudioBuffer &output) = 0;
};

class LadderFilter : public FilterBlockBase
{
    LadderCore core_[2];
    float gain_;
public:
    LadderFilter(PatchCtrls* c, PatchCvs* v, PatchState* s) : FilterBlockBase(c, v, s)
    {
        for (int i = 0; i < 2; i++) core_[i].Init(s->sampleRate);
        gain_ = 1.f;
    }
    void process(AudioBuffer &input, AudioBuffer &output) override
    {
        ReadMode();
        resoValue_ = ReadReso();
        float cutoff = Clamp(MapLog(ReadCutoff(), 0.f, 1.f, 10.f, 22000.f), 10.f, 20000.f);
        // 0..~4.2: self-oscillates in the top ~10% of the knob.
        float k = 4.2f * powf(resoValue_, 1.3f);
        for (int i = 0; i < 2; i++) core_[i].Set(cutoff, k);
        static const float modeGain[4] = { 1.4f, 1.1f, 0.6f, 0.9f };
        gain_ = modeGain[mode_] * MapExpo(resoValue_, 0.f, 1.f, 1.f, 0.7f);
        // Same "close fully at the bottom" behaviour as the SVF LP.
        float shut = (mode_ != 3 && cutoff <= 15.f) ? Map(cutoff, 10.f, 15.f, 0.f, 1.f) : 1.f;

        size_t size = output.getSize();
        for (int ch = 0; ch < 2; ch++)
        {
            float* in = input.getSamples(ch);
            float* out = output.getSamples(ch);
            for (size_t i = 0; i < size; i++)
            {
                float x = Clamp(in[i], -3.f, 3.f);
                float y = core_[ch].Process(x, mode_) * gain_ * shut;
                y *= 1.f - ef_[ch]->process(y);
                out[i] = CheapEqualPowerCrossFade(x, y * kFilterMakeupGain * 0.4f, patchCtrls_->filterVol);
            }
        }
    }
};

// --------------------------------------------------------------- Formant ---
class FormantFilter : public FilterBlockBase
{
    StateVariableFilter* bp_[2][3];
    float gain_;
    float sr_;
    // Vowels ordered dark -> bright: U, O, A, E, I (adult formants, Hz).
    const float vowels_[5][3] = {
        { 300.f, 870.f, 2240.f },
        { 570.f, 840.f, 2410.f },
        { 730.f, 1090.f, 2440.f },
        { 530.f, 1840.f, 2480.f },
        { 270.f, 2290.f, 3010.f },
    };
    const float amps_[3] = { 1.f, 0.7f, 0.45f };
public:
    FormantFilter(PatchCtrls* c, PatchCvs* v, PatchState* s) : FilterBlockBase(c, v, s)
    {
        sr_ = s->sampleRate;
        for (int ch = 0; ch < 2; ch++) for (int f = 0; f < 3; f++) bp_[ch][f] = StateVariableFilter::create(sr_);
        gain_ = 1.f;
    }
    ~FormantFilter() { for (int ch = 0; ch < 2; ch++) for (int f = 0; f < 3; f++) StateVariableFilter::destroy(bp_[ch][f]); }
    void process(AudioBuffer &input, AudioBuffer &output) override
    {
        ReadMode();
        resoValue_ = ReadReso();
        float pos = Clamp(ReadCutoff()) * 4.f;
        int a = Min((int)pos, 3);
        float frac = pos - a;
        static const float shift[4] = { 0.7f, 1.f, 1.35f, 1.8f };
        float q = MapExpo(resoValue_, 0.f, 1.f, 2.5f, 30.f);
        for (int f = 0; f < 3; f++)
        {
            float hz = (vowels_[a][f] + (vowels_[a + 1][f] - vowels_[a][f]) * frac) * shift[mode_];
            // Slight L/R spread on the upper formants for width.
            float spread = f == 0 ? 1.f : 1.f + 0.015f * f;
            bp_[0][f]->setBandPass(Clamp(hz / spread, 50.f, 18000.f), q);
            bp_[1][f]->setBandPass(Clamp(hz * spread, 50.f, 18000.f), q);
        }
        // BP peak gain is ~q; partial normalisation keeps high Q a bit hotter.
        gain_ = 2.2f * powf(q, -0.6f);

        size_t size = output.getSize();
        for (int ch = 0; ch < 2; ch++)
        {
            float* in = input.getSamples(ch);
            float* out = output.getSamples(ch);
            for (size_t i = 0; i < size; i++)
            {
                float x = Clamp(in[i], -3.f, 3.f);
                float y = 0;
                for (int f = 0; f < 3; f++) y += amps_[f] * bp_[ch][f]->process(x);
                y = SoftClip(y * gain_);
                y *= 1.f - ef_[ch]->process(y);
                out[i] = CheapEqualPowerCrossFade(x, y * kFilterMakeupGain * 0.4f, patchCtrls_->filterVol);
            }
        }
    }
};

// ------------------------------------------------- SVF notch / peak modes ---
class SvfExtra : public FilterBlockBase
{
    StateVariableFilter* svf_[2];
public:
    bool peak = false;
    SvfExtra(PatchCtrls* c, PatchCvs* v, PatchState* s) : FilterBlockBase(c, v, s)
    {
        for (int i = 0; i < 2; i++) svf_[i] = StateVariableFilter::create(s->sampleRate);
    }
    ~SvfExtra() { for (int i = 0; i < 2; i++) StateVariableFilter::destroy(svf_[i]); }
    void process(AudioBuffer &input, AudioBuffer &output) override
    {
        resoValue_ = ReadReso();
        float cutoff = Clamp(MapLog(ReadCutoff(), 0.f, 1.f, 10.f, 22000.f), 20.f, 20000.f);
        float reso = VariableCrossFade(0.5f, 10.f, resoValue_, 0.9f);
        for (int i = 0; i < 2; i++)
        {
            if (peak) svf_[i]->setPeak(cutoff, reso);
            else svf_[i]->setNotch(cutoff, reso * 0.3f + 0.2f); // wide notch reads better
        }
        float g = peak ? MapExpo(resoValue_, 0.f, 1.f, 0.4f, 0.15f) : 0.4f;
        size_t size = output.getSize();
        for (int ch = 0; ch < 2; ch++)
        {
            float* in = input.getSamples(ch);
            float* out = output.getSamples(ch);
            for (size_t i = 0; i < size; i++)
            {
                float x = Clamp(in[i], -3.f, 3.f);
                float y = svf_[ch]->process(x) * g;
                y *= 1.f - ef_[ch]->process(y);
                out[i] = CheapEqualPowerCrossFade(x, y * kFilterMakeupGain, patchCtrls_->filterVol);
            }
        }
    }
};
