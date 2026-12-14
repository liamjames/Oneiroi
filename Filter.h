#pragma once

#include "Commons.h"
#include "StateVariableFilter.h"
#include "ChaosNoise.h"
#include "DcBlockingFilter.h"
#include "EnvFollower.h"

enum FilterMode
{
    LP,
    BP,
    HP,
    CF,
};

enum FilterPosition
{
    POSITION_1,
    POSITION_2,
    POSITION_3,
    POSITION_4,
};

class Allpass
{
private:
    FloatArray line_;
    int s_, w_;
    float d_, c_, sr_;

public:
    Allpass(float sampleRate, int size)
    {
        sr_ = sampleRate;
        s_ = size;
        line_ = FloatArray::create(size);
        w_ = 0;
        d_ = 1.f;
        c_ = 0.7f;
    }
    ~Allpass()
    {
        FloatArray::destroy(line_);
    }

    static Allpass* create(float sampleRate, int size)
    {
        return new Allpass(sampleRate, size);
    }

    static void destroy(Allpass* obj)
    {
        delete obj;
    }

    void SetDelay(float d)
    {
        d_ = d;
    }

    void SetC(float c)
    {
        c_ = c;
    }

    inline float readAt(int index)
    {
        int r = w_ - index;
        if (r < 0)
        {
            r += s_;
        }

        return line_.getElement(r);
    }

    float Process(float in)
    {
        size_t idx = (size_t)d_;
        float y0 = readAt(idx);
        float y1 = readAt(idx + 1);
        float frac = d_ - idx;

        float out = Interpolator::linear(y0, y1, frac) + (-c_ * in);

        line_.setElement(w_, in + (c_ * out));

        w_ = (w_ + 1) % s_;

        return out;
    }

    float ProcessFixed(float in)
    {
        float out = 0;
        float delayedSample = line_.getElement(w_);

        out += c_ * delayedSample;
        out += in - c_ * out;

        line_.setElement(w_, out);
        w_ = (w_ + 1) % s_;

        return out;
    }
};

class CombFilter
{
private:
    Allpass* poles_[4];
    EnvFollower* ef_;
    float sampleRate_, reso_, out_;

public:
    CombFilter(float sampleRate)
    {
        sampleRate_ = sampleRate;
        poles_[0] = Allpass::create(sampleRate, 2); // Fixed
        poles_[1] = Allpass::create(sampleRate, 9600); // Variable
        poles_[2] = Allpass::create(sampleRate, 2); // Fixed
        poles_[3] = Allpass::create(sampleRate, 9600); // Variable
        ef_ = EnvFollower::create();
        reso_ = 0;
        out_ = 0;
    }
    ~CombFilter()
    {
        for (size_t i = 0; i < 4; i++)
        {
            Allpass::destroy(poles_[i]);
        }
        EnvFollower::destroy(ef_);
    }

    static CombFilter* create(float sampleRate)
    {
        return new CombFilter(sampleRate);
    }

    static void destroy(CombFilter* obj)
    {
        delete obj;
    }

    void SetFrequency(float freq)
    {
        float d = sampleRate_ / freq;
        //poles_[0]->SetDelay(d);
        poles_[1]->SetDelay(d);
        //poles_[2]->SetDelay(d);
        poles_[3]->SetDelay(d + d);
    }

    void SetResonance(float reso)
    {
        reso_ = reso;
    }

    float Process(float in)
    {
        float i = in + reso_ * out_;
        i *= 1.f - ef_->process(i);

        float o = poles_[0]->ProcessFixed(i);
        o = poles_[1]->Process(o);
        o = poles_[2]->ProcessFixed(o);
        o = poles_[3]->Process(o);

        out_ = o;

        return out_;
    }
};

/**
 * Three parallel bandpass SVFs per channel that morph through the vowels
 * U, O, A, E, I. The CUTOFF knob is the vowel position, RESONANCE is the Q and
 * the filter mode knob (SHIFT + CUTOFF) shifts the formants (small, normal,
 * large, huge).
 */
class FormantBank
{
private:
    StateVariableFilter* bp_[2][3];
    float gain_;

public:
    FormantBank(float sampleRate)
    {
        for (size_t ch = 0; ch < 2; ch++)
        {
            for (size_t f = 0; f < 3; f++)
            {
                bp_[ch][f] = StateVariableFilter::create(sampleRate);
            }
        }
        gain_ = 1.f;
    }
    ~FormantBank()
    {
        for (size_t ch = 0; ch < 2; ch++)
        {
            for (size_t f = 0; f < 3; f++)
            {
                StateVariableFilter::destroy(bp_[ch][f]);
            }
        }
    }

    static FormantBank* create(float sampleRate)
    {
        return new FormantBank(sampleRate);
    }

    static void destroy(FormantBank* obj)
    {
        delete obj;
    }

    /**
     * @param position 0..1, dark (U) to bright (I)
     * @param reso 0..1
     * @param mode 0..3, formant shift
     */
    void Set(float position, float reso, int mode)
    {
        // Adult formants (Hz), ordered dark -> bright.
        static const float vowels[5][3] = {
            { 300.f, 870.f, 2240.f },  // U
            { 570.f, 840.f, 2410.f },  // O
            { 730.f, 1090.f, 2440.f }, // A
            { 530.f, 1840.f, 2480.f }, // E
            { 270.f, 2290.f, 3010.f }, // I
        };
        static const float shift[4] = { 0.7f, 1.f, 1.35f, 1.8f };

        float pos = Clamp(position) * 4.f;
        int a = Min((int)pos, 3);
        float frac = pos - a;
        float q = MapExpo(reso, 0.f, 1.f, 2.5f, 30.f);
        for (size_t f = 0; f < 3; f++)
        {
            float hz = (vowels[a][f] + (vowels[a + 1][f] - vowels[a][f]) * frac) * shift[mode];
            // Slight L/R spread on the upper formants for width.
            float spread = 1.f + 0.015f * f;
            bp_[LEFT_CHANNEL][f]->setBandPass(Clamp(hz / spread, 50.f, 18000.f), q);
            bp_[RIGHT_CHANNEL][f]->setBandPass(Clamp(hz * spread, 50.f, 18000.f), q);
        }
        // BP peak gain is ~q; partial normalisation keeps high Q a bit hotter.
        gain_ = 2.2f * Power(q, -0.6f);
    }

    float Process(float in, int channel)
    {
        float y = bp_[channel][0]->process(in) +
            bp_[channel][1]->process(in) * 0.7f +
            bp_[channel][2]->process(in) * 0.45f;

        return SoftClip(y * gain_);
    }
};

class Filter
{
private:
    PatchCtrls* patchCtrls_;
    PatchCvs* patchCvs_;
    PatchState* patchState_;
    StateVariableFilter* filters_[2];
    CombFilter* combs_[2];
    FormantBank* formant_;
    EnvFollower* formantEf_[2];
    ChaosNoise noise_;
    FilterMode mode_, lastMode_;
    DcBlockingFilter* dc_[2];
    EnvFollower* ef_[2];

    float drive_;
    float freq_;
    float reso_, resoValue_;
    float amp_;
    float filterGain_;
    float dryWet_;
    float noiseLevel_;
    float feedback_;
    float family_; // 0 = SVF family, 1 = formant; ramps when switching

    void SetMode(float value)
    {
        FilterMode mode;

        if (value >= 0.75f)
        {
            mode = FilterMode::CF;
        }
        else if (value >= 0.5f)
        {
            mode = FilterMode::HP;
        }
        else if (value >= 0.25f)
        {
            mode = FilterMode::BP;
        }
        else
        {
            mode = FilterMode::LP;
        }

        if (mode == mode_)
        {
            return;
        }

        mode_ = mode;
    }

    void SetFreq(float value)
    {
        filterGain_ = kFilterLpGainMin;

        float cutoff = Clamp(MapLog(value, 0.f, 1.f, 10.f, 22000.f), 10.f, 22000.f);

        switch (mode_)
        {
        case FilterMode::LP:
            {
                filters_[LEFT_CHANNEL]->setLowPass(cutoff, reso_);
                filters_[RIGHT_CHANNEL]->setLowPass(cutoff, reso_);
                // Shut the filter off when the frequency is really low.
                float g = MapExpo(resoValue_, 0.f, 1.f, kFilterLpGainMax, kFilterLpGainMin);
                filterGain_ = cutoff <= 15.f ? Map(cutoff, 10.f, 15.f, 0.f, g) : g;
                break;
            }
        case FilterMode::BP:
            {
                filters_[LEFT_CHANNEL]->setBandPass(cutoff, reso_);
                filters_[RIGHT_CHANNEL]->setBandPass(cutoff, reso_);
                filterGain_ = MapExpo(resoValue_, 0.f, 1.f, kFilterBpGainMin, kFilterBpGainMax);
            }
            break;
        case FilterMode::HP:
            {
                filters_[LEFT_CHANNEL]->setHighPass(cutoff, reso_);
                filters_[RIGHT_CHANNEL]->setHighPass(cutoff, reso_);
                // Shut the filter off when the frequency is really high.
                float g = MapExpo(resoValue_, 0.f, 1.f, kFilterHpGainMax, kFilterHpGainMin);
                filterGain_ = cutoff >= 20000.f ? Map(cutoff, 15000, 20000, g, 0.f) : g;
                break;
            }
        case FilterMode::CF:
            float f = Clamp(Map(value, 0.f, 1.f, 100.f, 15000.f), 100.f, 15000.f);
            float r = Clamp(VariableCrossFade(0.f, 0.8f, resoValue_, 0.9f), 0.f, 0.8f);
            combs_[LEFT_CHANNEL]->SetFrequency(f);
            combs_[LEFT_CHANNEL]->SetResonance(r);
            combs_[RIGHT_CHANNEL]->SetFrequency(f);
            combs_[RIGHT_CHANNEL]->SetResonance(r);
            filterGain_ = MapExpo(resoValue_, 0.f, 1.f, kFilterCombGainMax, kFilterCombGainMin);
            break;
        }
        noise_.SetFreq(cutoff);
    }

    void SetReso(float value)
    {
        resoValue_ = Clamp(value);
        reso_ = VariableCrossFade(0.5f, 10.f, value, 0.9f);
        drive_ = VariableCrossFade(0.f, 0.02f, value, 0.15f, 0.9f);
        noiseLevel_ = VariableCrossFade(0.f, 0.1f, value, 0.15f, 0.9f);
    }

public:
    Filter(PatchCtrls* patchCtrls, PatchCvs* patchCvs, PatchState* patchState)
    {
        patchCtrls_ = patchCtrls;
        patchCvs_ = patchCvs;
        patchState_ = patchState;

        noise_.Init(patchState_->sampleRate);
        noise_.SetChaos(kFilterChaosNoise);

        for (size_t i = 0; i < 2; i++)
        {
            filters_[i] = StateVariableFilter::create(patchState_->sampleRate);
            combs_[i] = CombFilter::create(patchState_->sampleRate);
            dc_[i] = DcBlockingFilter::create();
            ef_[i] = EnvFollower::create();
            formantEf_[i] = EnvFollower::create();
        }
        formant_ = FormantBank::create(patchState_->sampleRate);
        family_ = patchCtrls_->filterFamily > 0.5f ? 1.f : 0.f;

        mode_ = lastMode_ = FilterMode::LP;
        freq_ = 22000.f;
        amp_ = Db2A(120);
    }
    ~Filter()
    {
        for (size_t i = 0; i < 2; i++)
        {
            StateVariableFilter::destroy(filters_[i]);
            CombFilter::destroy(combs_[i]);
            DcBlockingFilter::destroy(dc_[i]);
            EnvFollower::destroy(ef_[i]);
            EnvFollower::destroy(formantEf_[i]);
        }
        FormantBank::destroy(formant_);
    }

    static Filter* create(PatchCtrls* patchCtrls, PatchCvs* patchCvs, PatchState* patchState)
    {
        return new Filter(patchCtrls, patchCvs, patchState);
    }

    static void destroy(Filter* obj)
    {
        delete obj;
    }

    void process(AudioBuffer &input, AudioBuffer &output)
    {
        size_t size = output.getSize();

        FloatArray leftIn = input.getSamples(LEFT_CHANNEL);
        FloatArray rightIn = input.getSamples(RIGHT_CHANNEL);
        FloatArray leftOut = output.getSamples(LEFT_CHANNEL);
        FloatArray rightOut = output.getSamples(RIGHT_CHANNEL);

        SetMode(patchCtrls_->filterMode);
        if (mode_ != lastMode_)
        {
            lastMode_ = mode_;
            patchState_->filterModeFlag = true;
        }
        else
        {
            patchState_->filterModeFlag = false;
        }

        float r = Modulate(patchCtrls_->filterResonance, patchCtrls_->filterResonanceModAmount, patchState_->modValue, patchCtrls_->filterResonanceCvAmount, patchCvs_->filterResonance, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters);
        SetReso(r);

        float c = Modulate(patchCtrls_->filterCutoff, patchCtrls_->filterCutoffModAmount, patchState_->modValue, patchCtrls_->filterCutoffCvAmount, patchCvs_->filterCutoff, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters);
        SetFreq(c);

        // Ramp towards the selected family so that switching doesn't click.
        float familyTarget = patchCtrls_->filterFamily > 0.5f ? 1.f : 0.f;
        if (family_ > 0.f || familyTarget > 0.f)
        {
            formant_->Set(c, resoValue_, (int)mode_);
        }

        if (StartupPhase::STARTUP_DONE != patchState_->startupPhase)
        {
            return;
        }

        for (size_t i = 0; i < size; i++)
        {
            float n = noise_.Process() * noiseLevel_;

            float lIn = Clamp(leftIn[i], -3.f, 3.f);
            float rIn = Clamp(rightIn[i], -3.f, 3.f);

            float ls = SoftClip(lIn * amp_ + n);
            float rs = SoftClip(rIn * amp_ + n);

            float lf = LinearCrossFade(lIn + n, ls, drive_);
            float rf = LinearCrossFade(rIn + n, rs, drive_);

            if (family_ != familyTarget)
            {
                family_ = familyTarget > family_ ? Min(family_ + kFamilyFadeInc, 1.f) : Max(family_ - kFamilyFadeInc, 0.f);
            }

            // The SVF family keeps running while the formant is selected so
            // that its comb delay lines never replay stale audio on return.
            float lo, ro;
            if (FilterMode::CF == mode_)
            {
                lo = HardClip(combs_[LEFT_CHANNEL]->Process(lf) * filterGain_);
                ro = HardClip(combs_[RIGHT_CHANNEL]->Process(rf) * filterGain_);
                lo = dc_[LEFT_CHANNEL]->process(lo);
                ro = dc_[RIGHT_CHANNEL]->process(ro);
            }
            else
            {
                lo = filters_[LEFT_CHANNEL]->process(lf) * filterGain_;
                ro = filters_[RIGHT_CHANNEL]->process(rf) * filterGain_;
                lo *= 1.f - ef_[LEFT_CHANNEL]->process(lo);
                ro *= 1.f - ef_[RIGHT_CHANNEL]->process(ro);
            }

            if (family_ > 0.f)
            {
                float lv = formant_->Process(lIn, LEFT_CHANNEL);
                float rv = formant_->Process(rIn, RIGHT_CHANNEL);
                lv *= 1.f - formantEf_[LEFT_CHANNEL]->process(lv);
                rv *= 1.f - formantEf_[RIGHT_CHANNEL]->process(rv);
                lo = LinearCrossFade(lo, lv * kFormantMakeupGain, family_);
                ro = LinearCrossFade(ro, rv * kFormantMakeupGain, family_);
            }

            leftOut[i] = CheapEqualPowerCrossFade(lIn, lo * kFilterMakeupGain, patchCtrls_->filterVol);
            rightOut[i] = CheapEqualPowerCrossFade(rIn, ro * kFilterMakeupGain, patchCtrls_->filterVol);
        }
    }
};