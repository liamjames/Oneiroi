#pragma once

#include "Commons.h"
#include "DelayLine.h"
#include "BiquadFilter.h"
#include "EnvFollower.h"
#include "DcBlockingFilter.h"
#include "Compressor.h"

class Pole
{
public:
    Pole(float sampleRate)
    {
        sampleRate_ = sampleRate;
        msr_ = sampleRate_ / 1000.f;

        for (size_t i = 0; i < 2; i++)
        {
            delays_[i] = DelayLine::create(kResoBufferSize);
            lpfs_[i] = BiquadFilter::create(sampleRate_);
            dc_[i] = DcBlockingFilter::create();
            ef_[i] = EnvFollower::create();
        }

        reso_ = FilterStage::BUTTERWORTH_Q;
        offset_ = 0;
        feedback_ = 0;
        filter_ = 0;
        detune_ = 0;
        infinite_ = false;
        outs_[0] = outs_[1] = 0;
    }
    ~Pole()
    {
        for (size_t i = 0; i < 2; i++)
        {
            DelayLine::destroy(delays_[i]);
            BiquadFilter::destroy(lpfs_[i]);
            DcBlockingFilter::destroy(dc_[i]);
            EnvFollower::destroy(ef_[i]);
        }
    }

    static Pole* create(float sampleRate)
    {
        return new Pole(sampleRate);
    }

    static void destroy(Pole* pole)
    {
        delete pole;
    }

    // Silence the loops (used before fading back in after a type switch).
    void Clear()
    {
        for (size_t i = 0; i < 2; i++)
        {
            delays_[i]->clear();
            outs_[i] = 0;
        }
    }

    float GetSemiOffset()
    {
        return offset_;
    }

    /**
     * @param offset Semitones, -24 to 24
     */
    void SetSemiOffset(float offset)
    {
        offset_ = offset * -0.5f + 17.667f;
        SetNote();
    }

    void SetFilter(float filter)
    {
        filter_ = filter;
        SetFreq();
    }

    void SetFeedback(float feedback)
    {
        infinite_ = feedback > kResoInfiniteFeedbackThreshold;
        feedback_ = VariableCrossFade(0.f, 1.f, feedback, kResoInfiniteFeedbackThreshold - 0.01f);
    }

    void SetDissonance(float detune)
    {
        detune_ = detune;
        SetNote();
    }

    void SetReso(float reso)
    {
        reso_ = reso;
        SetFreq();
    }

    // Process just one of the two channels.
    float Process(float in, int channel)
    {
        float out = lpfs_[channel]->process(outs_[channel]) * feedback_;

        float mix = HardClip(dc_[channel]->process(in + out));

        // Handle infinite feedback.
        if (infinite_)
        {
            mix *= feedback_ * kResoInfiniteFeedbackLevel - ef_[channel]->process(mix);
        }

        delays_[channel]->write(mix);
        outs_[channel] = delays_[channel]->read(delayTimes_[channel]);

        return out;
    }

    void Process(float leftIn, float rightIn, float &leftOut, float &rightOut)
    {
        leftOut = lpfs_[LEFT_CHANNEL]->process(outs_[LEFT_CHANNEL]) * feedback_;
        rightOut = lpfs_[RIGHT_CHANNEL]->process(outs_[RIGHT_CHANNEL]) * feedback_;

        float leftMix = HardClip(dc_[LEFT_CHANNEL]->process(leftIn + leftOut));
        float rightMix = HardClip(dc_[RIGHT_CHANNEL]->process(rightIn + rightOut));

        // Handle infinite feedback.
        if (infinite_)
        {
            leftMix *= feedback_ * kResoInfiniteFeedbackLevel - ef_[LEFT_CHANNEL]->process(leftMix);
            rightMix *= feedback_ * kResoInfiniteFeedbackLevel - ef_[RIGHT_CHANNEL]->process(rightMix);
        }

        delays_[LEFT_CHANNEL]->write(leftMix);
        delays_[RIGHT_CHANNEL]->write(rightMix);

        outs_[LEFT_CHANNEL] = delays_[LEFT_CHANNEL]->read(delayTimes_[LEFT_CHANNEL]);
        outs_[RIGHT_CHANNEL] = delays_[RIGHT_CHANNEL]->read(delayTimes_[RIGHT_CHANNEL]);
    }

private:
    DelayLine *delays_[2];
    BiquadFilter *lpfs_[2];
    EnvFollower *ef_[2];
    DcBlockingFilter* dc_[2];
    float delayTimes_[2], outs_[2];

    float sampleRate_, msr_;
    float lf_, rf_;
    float reso_;
    float offset_;
    float feedback_;
    float filter_;
    float detune_;

    bool infinite_;

    void SetFreq()
    {
        lpfs_[LEFT_CHANNEL]->setLowPass(M2F(lf_) + filter_, reso_);
        lpfs_[RIGHT_CHANNEL]->setLowPass(M2F(rf_) + filter_, reso_);
    }

    void SetNote()
    {
        lf_ = offset_ + detune_;
        rf_ = offset_ - detune_;

        delayTimes_[LEFT_CHANNEL] = Clamp(msr_ * Db2A(lf_), 0, kResoBufferSize);
        delayTimes_[RIGHT_CHANNEL] = Clamp(msr_ * Db2A(rf_), 0, kResoBufferSize);

        SetFreq();
    }
};

/**
 * Modal resonator: 12 two-pole modes per channel. DISSONANCE morphs the
 * partial ratios from harmonic, through a stiff string, to a free bar
 * (marimba/bell-like). FEEDBACK sets the decay time. No delay memory.
 */
class ModalBank
{
private:
    float a1_[2][kModalModes], a2_[2][kModalModes], g_[2][kModalModes];
    float y1_[2][kModalModes], y2_[2][kModalModes];
    float x1_[2], x2_[2];
    float ratios_[2][kModalModes], weights_[2][kModalModes];
    float sampleRate_, amp_, lastFreq_, lastFeedback_, lastDiss_;

    static float Ratio(int n, float diss)
    {
        // n is 1-based. Free-free bar ratios.
        static const float bar[kModalModes] = { 1.f, 2.756f, 5.404f, 8.933f, 13.344f, 18.64f, 24.81f, 31.87f, 39.81f, 48.6f, 58.3f, 68.9f };
        float harm = (float)n;
        float stiff = n * sqrtf(1.f + 0.012f * n * n) * 0.99405f; // / sqrt(1.012)
        if (diss < 0.5f)
        {
            float t = diss * 2.f;
            return expf(logf(harm) * (1.f - t) + logf(stiff) * t);
        }
        float t = (diss - 0.5f) * 2.f;

        return expf(logf(stiff) * (1.f - t) + logf(bar[n - 1]) * t);
    }

public:
    ModalBank(float sampleRate)
    {
        sampleRate_ = sampleRate;
        amp_ = 0.2f;
        memset(a1_, 0, sizeof(a1_));
        memset(a2_, 0, sizeof(a2_));
        memset(g_, 0, sizeof(g_));
        Clear();

        // Per-mode level: "pickup" position (different L/R for width) and a
        // gentle roll-off towards the upper modes.
        static const float pick[2] = { 0.13f, 0.29f };
        for (size_t ch = 0; ch < 2; ch++)
        {
            for (int n = 1; n <= kModalModes; n++)
            {
                weights_[ch][n - 1] = (fabsf(sinf(M_PI * n * pick[ch])) * 0.8f + 0.2f) * powf((float)n, -0.6f);
            }
        }
        lastFreq_ = lastFeedback_ = -1.f;
        lastDiss_ = -1.f;
    }
    ~ModalBank() {}

    static ModalBank* create(float sampleRate)
    {
        return new ModalBank(sampleRate);
    }

    static void destroy(ModalBank* obj)
    {
        delete obj;
    }

    void Clear()
    {
        memset(y1_, 0, sizeof(y1_));
        memset(y2_, 0, sizeof(y2_));
        memset(x1_, 0, sizeof(x1_));
        memset(x2_, 0, sizeof(x2_));
    }

    /**
     * @param freq Fundamental, Hz
     * @param feedback 0..1
     * @param diss 0..1
     */
    void Set(float freq, float feedback, float diss)
    {
        if (freq == lastFreq_ && feedback == lastFeedback_ && diss == lastDiss_)
        {
            return;
        }
        if (diss != lastDiss_)
        {
            for (int n = 1; n <= kModalModes; n++)
            {
                ratios_[0][n - 1] = Ratio(n, diss);
                ratios_[1][n - 1] = ratios_[0][n - 1] * (1.f + 0.004f * diss * n);
            }
        }
        lastFreq_ = freq;
        lastFeedback_ = feedback;
        lastDiss_ = diss;

        // Decay: 80 ms .. 12 s, ~60 s in the "infinite" zone.
        float t60 = feedback > kResoInfiniteFeedbackThreshold ? 60.f : 0.08f * Power(150.f, feedback);
        float k = -6.9078f / (t60 * sampleRate_);
        for (size_t ch = 0; ch < 2; ch++)
        {
            for (int m = 0; m < kModalModes; m++)
            {
                float f = freq * ratios_[ch][m];
                if (f > 0.45f * sampleRate_)
                {
                    g_[ch][m] = 0;
                    a1_[ch][m] = 0;
                    a2_[ch][m] = 0;
                    continue;
                }
                // Highs die faster. x is small, so a short series is exact
                // enough for exp(x).
                float x = k * (1.f + f * (1.f / 3000.f));
                float r = 1.f + x * (1.f + x * (0.5f + x * (1.f / 6.f)));
                float w = 2.f * M_PI * f / sampleRate_;
                a1_[ch][m] = 2.f * r * cosf(w);
                a2_[ch][m] = r * r;
                // Constant output power for noise-like input, whatever the decay.
                g_[ch][m] = sqrtf(1.f - r * r) * weights_[ch][m];
            }
        }
        amp_ = Map(feedback, 0.f, 1.f, 0.2f, 0.1f);
    }

    float Process(float in, int ch)
    {
        float e = in - x2_[ch];
        x2_[ch] = x1_[ch];
        x1_[ch] = in;
        float y = 0;
        for (int m = 0; m < kModalModes; m++)
        {
            float v = g_[ch][m] * e + a1_[ch][m] * y1_[ch][m] - a2_[ch][m] * y2_[ch][m];
            y2_[ch][m] = y1_[ch][m];
            y1_[ch][m] = v;
            y += v;
        }

        return HardClip(y * amp_, 2.f);
    }
};

/**
 * @brief This is taken from my Reaktor ensemble Aerosynth.
 *        https://www.native-instruments.com/de/reaktor-community/reaktor-user-library/entry/show/3431/
 *
 */
class Resonator
{
private:
    PatchCtrls* patchCtrls_;
    PatchCvs* patchCvs_;
    PatchState* patchState_;
    Pole* poles_[3];

    BiquadFilter *notches_[2];
    BiquadFilter *hs_[2];
    EnvFollower *ef_[2];
    ModalBank* modal_;
    EnvFollower *modalEf_[2];
    float type_; // 0 = comb, 1 = modal; ramps when switching

    float amp_;
    float dryWet_;
    float range_;
    float tune_;
    float oldTuning_;
    int ranges_[3];

    int task_;

    /**
     * @param idx 0 - 3
     * @param offset -24/24
     */
    void SetSemiOffset(int idx, float offset)
    {
        if (idx == 0)
        {
            poles_[0]->SetSemiOffset(offset);
            poles_[1]->SetSemiOffset(offset + poles_[1]->GetSemiOffset());
            poles_[2]->SetSemiOffset(offset + poles_[2]->GetSemiOffset());
        }
        else if (idx == 1)
        {
            poles_[1]->SetSemiOffset(offset + poles_[1]->GetSemiOffset());
        }
        else if (idx == 2)
        {
            poles_[2]->SetSemiOffset(offset + poles_[2]->GetSemiOffset());
        }
    }

    void SetTune(float value)
    {
        tune_ = value;

        // Spread the updates in time.
        task_ = (task_ + 1) % 6;
        if (task_ == 0)
        {
            SetSemiOffset(0, Map(tune_, 0.f, 1.f, -24, ranges_[0]));
        }
        if (tune_ < 0.5f && task_ == 1)
        {
            SetSemiOffset(1, Map(tune_, 0.f, 0.5f, -12, ranges_[1]));
        }
        if (tune_ < 0.3f && task_ == 2)
        {
            SetSemiOffset(2, Map(tune_, 0.f, 0.3f, -6, ranges_[2]));
        }
        if (tune_ >= 0.3f && tune_ < 0.7f && task_ == 3)
        {
            SetSemiOffset(2, Map(tune_, 0.3f, 0.7f, -6, ranges_[2]));
        }
        if (tune_ >= 0.5f && task_ == 4)
        {
            SetSemiOffset(1, Map(tune_, 0.5f, 1.f, -12, ranges_[1]));
        }
        if (tune_ >= 0.7f && task_ == 5)
        {
            SetSemiOffset(2, Map(tune_, 0.7f, 1.f, -6, ranges_[2]));
        }
    }

    void SetFeedback(float value, bool init = false)
    {
        float feedback = Map(value, 0.f, 1.f, 0.85f, 1.f);
        float reso = Map(value, 0.f, 1.f, 0.5f, 0.6f);
        float filter = Map(value, 0.f, 1.f, 5000.f, 10000.f);
        amp_ = Map(value, 0.f, 1.f, kResoGainMax, kResoGainMin) * 0.577f;
        for (int i = 0; i < 3; i++)
        {
            poles_[i]->SetFeedback(feedback);
            poles_[i]->SetReso(reso);
            poles_[i]->SetFilter(filter);
        }
    }

    /*
    void SetRange(float range)
    {
        range_ = Map(range, 0.f, kOne, 0.1f, 1.f);
    }
    */

    void SetDissonance(float value)
    {
        ranges_[0] = Map(value, 0.f, 1.f, 24, 16);
        ranges_[1] = Map(value, 0.f, 1.f, 12, 7);
        ranges_[2] = Map(value, 0.f, 1.f, 6, 13);

        poles_[0]->SetDissonance(value);
        poles_[1]->SetDissonance(value * 2.f);
        poles_[2]->SetDissonance(value * 3.f);
    }

public:
    Resonator(PatchCtrls* patchCtrls, PatchCvs* patchCvs, PatchState* patchState)
    {
        patchCtrls_ = patchCtrls;
        patchCvs_ = patchCvs;
        patchState_ = patchState;

        for (int i = 0; i < 3; i++)
        {
            poles_[i] = Pole::create(patchState_->sampleRate);
        }

        for (size_t i = 0; i < 2; i++)
        {
            notches_[i] = BiquadFilter::create(patchState_->sampleRate);
            notches_[i]->setNotch(8000.f, FilterStage::SALLEN_KEY_Q);
            hs_[i] = BiquadFilter::create(patchState_->sampleRate);
            hs_[i]->setHighShelf(8000.f, -24.f);
            ef_[i] = EnvFollower::create();
            modalEf_[i] = EnvFollower::create();
        }
        modal_ = ModalBank::create(patchState_->sampleRate);
        type_ = patchCtrls_->resonatorType >= 0.5f ? 1.f : 0.f;

        amp_ = 1.f;
        range_ = 1.f;
        task_ = 0;

        SetDissonance(0);
        SetTune(0);
        SetFeedback(0);
    }
    ~Resonator()
    {
        for (int i = 0; i < 3; i++)
        {
            Pole::destroy(poles_[i]);
        }
        for (size_t i = 0; i < 2; i++)
        {
            BiquadFilter::destroy(notches_[i]);
            BiquadFilter::destroy(hs_[i]);
            EnvFollower::destroy(ef_[i]);
            EnvFollower::destroy(modalEf_[i]);
        }
        ModalBank::destroy(modal_);
    }

    static Resonator* create(PatchCtrls* patchCtrls, PatchCvs* patchCvs, PatchState* patchState)
    {
        return new Resonator(patchCtrls, patchCvs, patchState);
    }

    static void destroy(Resonator* obj)
    {
        delete obj;
    }

    // Same note as pole 0 (the main comb), so TUNE lands on the same pitch
    // whichever type is selected.
    float BaseFreq(float tune)
    {
        float semis = Map(Clamp(tune), 0.f, 1.f, -24.f, ranges_[0]);

        return 1000.f / Db2A(semis * -0.5f + 17.667f);
    }

    void process(AudioBuffer &input, AudioBuffer &output)
    {
        size_t size = output.getSize();
        FloatArray leftIn = input.getSamples(LEFT_CHANNEL);
        FloatArray rightIn = input.getSamples(RIGHT_CHANNEL);
        FloatArray leftOut = output.getSamples(LEFT_CHANNEL);
        FloatArray rightOut = output.getSamples(RIGHT_CHANNEL);

        SetDissonance(patchCtrls_->resonatorDissonance);

        float t = Modulate(patchCtrls_->resonatorTune, patchCtrls_->resonatorTuneModAmount, patchState_->modValue, patchCtrls_->resonatorTuneCvAmount, patchCvs_->resonatorTune, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters);

        float f = Modulate(patchCtrls_->resonatorFeedback, patchCtrls_->resonatorFeedbackModAmount, patchState_->modValue, patchCtrls_->resonatorFeedbackCvAmount, patchCvs_->resonatorFeedback, -1.f, 1.f, patchState_->modAttenuverters, patchState_->cvAttenuverters);
        SetFeedback(f);

        // Ramp towards the selected type so that switching doesn't click.
        // Only the type(s) that can be heard are computed; one that is coming
        // back is cleared first so it doesn't replay stale audio.
        float typeTarget = patchCtrls_->resonatorType >= 0.5f ? 1.f : 0.f;
        if (typeTarget == 1.f && type_ == 0.f)
        {
            modal_->Clear();
        }
        else if (typeTarget == 0.f && type_ == 1.f)
        {
            for (int i = 0; i < 3; i++)
            {
                poles_[i]->Clear();
            }
        }
        bool runComb = type_ < 1.f || typeTarget < 1.f;
        bool runModal = type_ > 0.f || typeTarget > 0.f;
        if (runModal)
        {
            modal_->Set(BaseFreq(t), Clamp(f), patchCtrls_->resonatorDissonance);
        }

        ParameterInterpolator tuningParam(&oldTuning_, t, size);

        for (size_t i = 0; i < size; i++)
        {
            if (type_ != typeTarget)
            {
                type_ = typeTarget > type_ ? Min(type_ + kFamilyFadeInc, 1.f) : Max(type_ - kFamilyFadeInc, 0.f);
            }

            float lIn = Clamp(leftIn[i], -3.f, 3.f);
            float rIn = Clamp(rightIn[i], -3.f, 3.f);

            float tune = tuningParam.Next();
            float oLeft = 0, oRight = 0;
            if (runComb)
            {
                SetTune(tune);

                float left = poles_[1]->Process(lIn, LEFT_CHANNEL);
                float right = poles_[2]->Process(rIn, RIGHT_CHANNEL);

                oLeft = left * 0.75f + right * 0.25f;
                oRight = left * 0.25f + right * 0.75f;

                left = 0;
                right = 0;
                poles_[0]->Process(lIn, rIn, left, right);
                oLeft += left;
                oRight += right;

                oLeft *= 1.f - ef_[LEFT_CHANNEL]->process(oLeft);
                oRight *= 1.f - ef_[RIGHT_CHANNEL]->process(oRight);

                oLeft *= amp_;
                oRight *= amp_;

                oLeft = notches_[LEFT_CHANNEL]->process(oLeft);
                oRight = notches_[RIGHT_CHANNEL]->process(oRight);

                oLeft = hs_[LEFT_CHANNEL]->process(oLeft);
                oRight = hs_[RIGHT_CHANNEL]->process(oRight);
            }

            if (runModal)
            {
                float mLeft = modal_->Process(lIn, LEFT_CHANNEL);
                float mRight = modal_->Process(rIn, RIGHT_CHANNEL);
                mLeft *= 1.f - modalEf_[LEFT_CHANNEL]->process(mLeft);
                mRight *= 1.f - modalEf_[RIGHT_CHANNEL]->process(mRight);
                oLeft = LinearCrossFade(oLeft, mLeft, type_);
                oRight = LinearCrossFade(oRight, mRight, type_);
            }

            leftOut[i] = CheapEqualPowerCrossFade(lIn, oLeft * kResoMakeupGain, patchCtrls_->resonatorVol, 1.4f);
            rightOut[i] = CheapEqualPowerCrossFade(rIn, oRight * kResoMakeupGain, patchCtrls_->resonatorVol, 1.4f);
        }
    }
};
