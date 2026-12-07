#include <jni.h>
#include <oboe/Oboe.h>
#include <android/log.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#define LOG_TAG "VoxStudioOboe"

struct VocalParams {
    std::atomic<float> inputGain{1.2f};
    std::atomic<float> gateDb{-52.0f};
    std::atomic<float> monitorOn{0.0f};
    std::atomic<float> monitorVol{0.85f};
    std::atomic<float> masterBoost{1.0f};
    std::atomic<float> limiterOn{1.0f};

    std::atomic<float> autoTuneOn{1.0f};
    std::atomic<float> tuneStrength{0.95f};
    std::atomic<float> retuneSpeed{0.85f};
    std::atomic<float> autoTuneMix{1.0f};
    std::atomic<int>   keyRoot{0};
    std::atomic<int>   scaleIndex{0};
    std::atomic<float> formantOn{1.0f};
    std::atomic<float> pitchShiftSt{0.0f};
    std::atomic<float> formantShiftSt{0.0f};

    std::atomic<float> eqOn{1.0f};
    std::atomic<float> eqHpfHz{85.0f};
    std::atomic<float> eqLowDb{0.0f};
    std::atomic<float> eqMidDb{1.5f};
    std::atomic<float> eqHighDb{3.0f};
    std::atomic<float> radioOn{0.0f};

    std::atomic<float> compOn{1.0f};
    std::atomic<float> compThreshDb{-22.0f};
    std::atomic<float> compRatio{4.0f};
    std::atomic<float> compMakeupDb{2.0f};

    std::atomic<float> enhancerOn{1.0f};
    std::atomic<float> enhancerAmt{0.45f};
    std::atomic<float> enhancerMix{0.35f};

    std::atomic<float> distOn{0.0f};
    std::atomic<int>   distType{0};
    std::atomic<float> distDrive{25.0f};
    std::atomic<float> distMix{0.30f};

    std::atomic<float> chorusOn{1.0f};
    std::atomic<float> chorusRateHz{1.4f};
    std::atomic<float> chorusDepthMs{4.0f};
    std::atomic<float> chorusMix{0.20f};

    std::atomic<float> doublerOn{1.0f};
    std::atomic<float> doublerWidthMs{22.0f};
    std::atomic<float> doublerMix{0.25f};

    std::atomic<float> delayOn{1.0f};
    std::atomic<float> delayMs{260.0f};
    std::atomic<float> delayFb{0.26f};
    std::atomic<float> delayMix{0.18f};

    std::atomic<float> reverbOn{1.0f};
    std::atomic<float> reverbRoom{0.68f};
    std::atomic<float> reverbDamp{0.45f};
    std::atomic<float> reverbMix{0.24f};

    std::atomic<float> beatOn{0.0f};
    std::atomic<float> beatVol{0.65f};
    std::atomic<float> beatBpm{120.0f};

    std::atomic<float> inPeak{0.0f};
    std::atomic<float> outPeak{0.0f};
    std::atomic<int>   detectedMidi{-1};
    std::atomic<int>   targetMidi{-1};
};

class Biquad {
public:
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    float z1 = 0, z2 = 0;

    void setHighPass(float sr, float fc, float q = 0.707f) {
        fc = std::clamp(fc, 20.0f, sr * 0.45f);
        float w = 2.0f * 3.14159265f * fc / sr;
        float cw = std::cos(w), sw = std::sin(w), alpha = sw / (2.0f * q);
        float a0 = 1.0f + alpha;
        b0 = ((1.0f + cw) * 0.5f) / a0;
        b1 = -(1.0f + cw) / a0;
        b2 = ((1.0f + cw) * 0.5f) / a0;
        a1 = (-2.0f * cw) / a0;
        a2 = (1.0f - alpha) / a0;
    }

    void setLowPass(float sr, float fc, float q = 0.707f) {
        fc = std::clamp(fc, 60.0f, sr * 0.45f);
        float w = 2.0f * 3.14159265f * fc / sr;
        float cw = std::cos(w), sw = std::sin(w), alpha = sw / (2.0f * q);
        float a0 = 1.0f + alpha;
        b0 = ((1.0f - cw) * 0.5f) / a0;
        b1 = (1.0f - cw) / a0;
        b2 = ((1.0f - cw) * 0.5f) / a0;
        a1 = (-2.0f * cw) / a0;
        a2 = (1.0f - alpha) / a0;
    }

    void setBandPass(float sr, float fc, float q = 1.8f) {
        fc = std::clamp(fc, 80.0f, sr * 0.45f);
        float w = 2.0f * 3.14159265f * fc / sr;
        float cw = std::cos(w), sw = std::sin(w), alpha = sw / (2.0f * q);
        float a0 = 1.0f + alpha;
        b0 = alpha / a0; b1 = 0.0f; b2 = -alpha / a0;
        a1 = (-2.0f * cw) / a0; a2 = (1.0f - alpha) / a0;
    }

    void setPeak(float sr, float fc, float q, float gainDb) {
        float A = std::pow(10.0f, gainDb / 40.0f);
        float w = 2.0f * 3.14159265f * fc / sr;
        float cw = std::cos(w), sw = std::sin(w), alpha = sw / (2.0f * q);
        float a0 = 1.0f + alpha / A;
        b0 = (1.0f + alpha * A) / a0;
        b1 = (-2.0f * cw) / a0;
        b2 = (1.0f - alpha * A) / a0;
        a1 = (-2.0f * cw) / a0;
        a2 = (1.0f - alpha / A) / a0;
    }

    void setLowShelf(float sr, float fc, float gainDb) {
        float A = std::pow(10.0f, gainDb / 40.0f);
        float w = 2.0f * 3.14159265f * fc / sr;
        float cw = std::cos(w), sw = std::sin(w);
        float beta = std::sqrt(A) / 0.707f * sw;
        float a0 = (A + 1) + (A - 1) * cw + beta;
        b0 = (A * ((A + 1) - (A - 1) * cw + beta)) / a0;
        b1 = (2 * A * ((A - 1) - (A + 1) * cw)) / a0;
        b2 = (A * ((A + 1) - (A - 1) * cw - beta)) / a0;
        a1 = (-2 * ((A - 1) + (A + 1) * cw)) / a0;
        a2 = ((A + 1) + (A - 1) * cw - beta) / a0;
    }

    void setHighShelf(float sr, float fc, float gainDb) {
        float A = std::pow(10.0f, gainDb / 40.0f);
        float w = 2.0f * 3.14159265f * fc / sr;
        float cw = std::cos(w), sw = std::sin(w);
        float beta = std::sqrt(A) / 0.707f * sw;
        float a0 = (A + 1) - (A - 1) * cw + beta;
        b0 = (A * ((A + 1) + (A - 1) * cw + beta)) / a0;
        b1 = (-2 * A * ((A - 1) + (A + 1) * cw)) / a0;
        b2 = (A * ((A + 1) + (A - 1) * cw - beta)) / a0;
        a1 = (2 * ((A - 1) - (A + 1) * cw)) / a0;
        a2 = ((A + 1) - (A - 1) * cw - beta) / a0;
    }

    inline float process(float x) {
        float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

class VocalDspChain {
public:
    void prepare(float sampleRate) {
        sr = sampleRate;
        ring.assign(8192, 0.0f);
        anaBuf.assign(1024, 0.0f);
        dsBuf.assign(256, 0.0f);

        int maxDelaySamples = static_cast<int>(sr * 1.0f) + 16;
        delayBufL.assign(maxDelaySamples, 0.0f);
        delayBufR.assign(maxDelaySamples, 0.0f);
        chorusBuf.assign(static_cast<int>(sr * 0.1f) + 16, 0.0f);
        doublerBufL.assign(static_cast<int>(sr * 0.1f) + 16, 0.0f);
        doublerBufR.assign(static_cast<int>(sr * 0.1f) + 16, 0.0f);

        const int combLensL[4] = {1116, 1188, 1277, 1356};
        const int combLensR[4] = {1139, 1211, 1300, 1379};
        const int apLens[2]    = {556, 441};
        float scale = sr / 44100.0f;
        for (int i = 0; i < 4; ++i) {
            combL[i].assign(static_cast<int>(combLensL[i] * scale) + 8, 0.0f);
            combR[i].assign(static_cast<int>(combLensR[i] * scale) + 8, 0.0f);
            combIdxL[i] = combIdxR[i] = 0;
            combLpL[i] = combLpR[i] = 0.0f;
        }
        for (int i = 0; i < 2; ++i) {
            apL[i].assign(static_cast<int>(apLens[i] * scale) + 8, 0.0f);
            apR[i].assign(static_cast<int>((apLens[i] + 23) * scale) + 8, 0.0f);
            apIdxL[i] = apIdxR[i] = 0;
        }

        hpf.setHighPass(sr, 85.0f);
        radioBp.setBandPass(sr, 1450.0f, 1.9f);
        enhHp.setHighPass(sr, 3200.0f);
        enhPresence.setPeak(sr, 3600.0f, 0.9f, 2.5f);
        delayToneL.setLowPass(sr, 4200.0f);
        delayToneR.setLowPass(sr, 4200.0f);
    }

    void processBlock(const float* inMono, float* outStereo, int numFrames, VocalParams& p) {
        bool eqOn = p.eqOn.load() > 0.5f;
        hpf.setHighPass(sr, eqOn ? p.eqHpfHz.load() : 20.0f);
        eqLow.setLowShelf(sr, 120.0f, eqOn ? p.eqLowDb.load() : 0.0f);
        eqMid.setPeak(sr, 1500.0f, 1.0f, eqOn ? p.eqMidDb.load() : 0.0f);
        eqHigh.setHighShelf(sr, 6000.0f, eqOn ? p.eqHighDb.load() : 0.0f);

        float gateLin = std::pow(10.0f, p.gateDb.load() / 20.0f);
        float inGain = p.inputGain.load();
        bool autoOn = p.autoTuneOn.load() > 0.5f;
        float strength = autoOn ? p.tuneStrength.load() : 0.0f;
        float retuneSpeed = p.retuneSpeed.load();
        float autoMix = p.autoTuneMix.load();
        bool formOn = p.formantOn.load() > 0.5f;
        float manualRatio = formOn ? std::pow(2.0f, p.pitchShiftSt.load() / 12.0f) : 1.0f;
        float formantRatio = formOn ? std::pow(2.0f, p.formantShiftSt.load() / 12.0f) : 1.0f;
        int keyRoot = p.keyRoot.load();
        int scaleIdx = p.scaleIndex.load();

        bool radioOn = eqOn && (p.radioOn.load() > 0.5f);
        bool compOn = p.compOn.load() > 0.5f;
        float compThresh = p.compThreshDb.load();
        float compRatio = p.compRatio.load();
        float compMakeup = compOn ? std::pow(10.0f, p.compMakeupDb.load() / 20.0f) : 1.0f;

        bool enhOn = p.enhancerOn.load() > 0.5f;
        float enhAmt = enhOn ? p.enhancerAmt.load() : 0.0f;
        float enhMix = enhOn ? p.enhancerMix.load() : 0.0f;
        enhPresence.setPeak(sr, 3600.0f, 0.9f, enhAmt * 5.0f);

        bool distOn = p.distOn.load() > 0.5f;
        int distType = p.distType.load();
        float distDrive = 1.0f + (p.distDrive.load() / 100.0f) * 16.0f;
        float distMix = distOn ? p.distMix.load() : 0.0f;

        bool chOn = p.chorusOn.load() > 0.5f;
        float chRate = p.chorusRateHz.load();
        float chDepthSamples = (p.chorusDepthMs.load() / 1000.0f) * sr;
        float chMix = chOn ? p.chorusMix.load() : 0.0f;

        bool dblOn = p.doublerOn.load() > 0.5f;
        float dblWidthSamp = (p.doublerWidthMs.load() / 1000.0f) * sr;
        float dblMix = dblOn ? p.doublerMix.load() : 0.0f;

        bool dlyOn = p.delayOn.load() > 0.5f;
        int dlySamples = std::clamp(static_cast<int>((p.delayMs.load() / 1000.0f) * sr), 64, static_cast<int>(delayBufL.size()) - 2);
        float dlyFb = dlyOn ? p.delayFb.load() : 0.0f;
        float dlyMix = dlyOn ? p.delayMix.load() : 0.0f;

        bool revOn = p.reverbOn.load() > 0.5f;
        float revRoom = 0.70f + p.reverbRoom.load() * 0.28f;
        float revDamp = p.reverbDamp.load() * 0.55f;
        float revMix = revOn ? p.reverbMix.load() : 0.0f;

        bool monOn = p.monitorOn.load() > 0.5f;
        float monGain = monOn ? p.monitorVol.load() : 0.0f;
        float masterBoost = p.masterBoost.load();
        bool limiterOn = p.limiterOn.load() > 0.5f;

        bool beatOn = p.beatOn.load() > 0.5f;
        float beatVol = p.beatVol.load();
        float bpm = p.beatBpm.load();

        float maxIn = 0.0f, maxOut = 0.0f;

        for (int i = 0; i < numFrames; ++i) {
            float x = inMono[i] * inGain;
            maxIn = std::max(maxIn, std::abs(x));

            float targetG = std::abs(x) > gateLin ? 1.0f : 0.0f;
            gateEnv += (targetG - gateEnv) * (targetG > gateEnv ? 0.08f : 0.002f);
            x *= gateEnv;

            totalWritten++;
            ring[totalWritten & 8191] = x;

            anaBuf[anaCount++] = x;
            if (anaCount == 1024) {
                float energy = 0.0f;
                for (int k = 0; k < 1024; ++k) energy += anaBuf[k] * anaBuf[k];
                float rms = std::sqrt(energy / 1024.0f);

                if (rms > gateLin * 1.15f) {
                    float f0 = detectPitch();
                    if (f0 > 70.0f && f0 < 750.0f) {
                        periodSamples += (sr / f0 - periodSamples) * 0.45f;
                        voiced = true;
                        float midiF = 69.0f + 12.0f * std::log2(f0 / 440.0f);
                        int snapped = snapMidi(midiF, keyRoot, scaleIdx);
                        p.detectedMidi.store(static_cast<int>(std::round(midiF)));
                        p.targetMidi.store(snapped);

                        if (strength > 0.01f) {
                            float targetHz = 440.0f * std::pow(2.0f, (snapped - 69) / 12.0f);
                            float r = std::clamp(targetHz / f0, 0.5f, 2.0f);
                            autoRatio = 1.0f + (r - 1.0f) * strength;
                        } else {
                            autoRatio = 1.0f;
                        }
                    } else {
                        voiced = false; autoRatio = 1.0f;
                    }
                } else {
                    voiced = false; autoRatio = 1.0f;
                    p.detectedMidi.store(-1);
                }
                std::copy(anaBuf.begin() + 256, anaBuf.end(), anaBuf.begin());
                anaCount = 768;
            }

            float targetRatio = autoRatio * manualRatio;
            float coeff = 0.0006f + retuneSpeed * 0.015f;
            smoothedRatio += (targetRatio - smoothedRatio) * coeff;
            voicedEnv += ((voiced ? 1.0f : 0.0f) - voicedEnv) * 0.01f;

            bool needsPsola = std::abs(smoothedRatio - 1.0f) > 0.002f || std::abs(formantRatio - 1.0f) > 0.002f;
            float v = x;
            if (needsPsola) {
                float pLen = voiced ? periodSamples : 220.0f;
                if (readAnchor == 0.0f) readAnchor = static_cast<float>(totalWritten - 1200);
                while (totalWritten - readAnchor > 2600.0f) readAnchor += pLen;
                while (totalWritten - readAnchor < 650.0f)  readAnchor -= pLen;

                if (--samplesUntilGrain <= 0.0f) {
                    spawnGrain(readAnchor, pLen);
                    readAnchor += pLen;
                    samplesUntilGrain = std::max(16.0f, pLen / std::clamp(smoothedRatio, 0.5f, 2.0f));
                }

                float sum = 0.0f, wSum = 0.0f;
                for (auto& g : grains) {
                    if (!g.active) continue;
                    float np = g.pos / g.halfLen;
                    if (np >= 1.0f) { g.active = false; continue; }
                    float w = 0.5f * (1.0f + std::cos(3.14159265f * np));
                    sum += readRing(g.center + g.pos) * w;
                    wSum += w;
                    g.pos += formantRatio;
                }
                float psolaOut = wSum > 0.15f ? sum / std::max(0.5f, wSum) : x;
                float blend = (std::abs(formantRatio - 1.0f) > 0.02f || std::abs(manualRatio - 1.0f) > 0.05f) ? 1.0f : voicedEnv;
                float proc = x * (1.0f - blend) + psolaOut * blend;
                float dryRef = readRing(static_cast<float>(totalWritten - 1200));
                v = dryRef * (1.0f - autoMix) + proc * autoMix;
            }

            v = eqHigh.process(eqMid.process(eqLow.process(hpf.process(v))));
            if (radioOn) v = radioBp.process(v) * 1.45f;

            if (compOn) {
                float absV = std::max(1e-6f, std::abs(v));
                compEnv += (absV - compEnv) * (absV > compEnv ? 0.012f : 0.0008f);
                float envDb = 20.0f * std::log10(compEnv);
                float gainDb = 0.0f;
                if (envDb > compThresh) {
                    gainDb = (compThresh + (envDb - compThresh) / compRatio) - envDb;
                }
                v *= std::pow(10.0f, gainDb / 20.0f) * compMakeup;
            }

            if (enhMix > 0.001f) {
                float pres = enhPresence.process(v);
                float hi = enhHp.process(pres);
                float exc = std::tanh(hi * 2.8f + 0.2f * hi * hi);
                v = pres * (1.0f - enhMix * 0.25f) + exc * enhMix * (0.4f + enhAmt * 1.1f);
            }

            if (distMix > 0.001f) {
                float d = v * distDrive;
                float wet = v;
                if (distType == 0) wet = std::tanh(d + 0.12f * d * d);
                else if (distType == 2) wet = std::clamp(d * 0.7f, -0.55f, 0.55f) * 1.45f;
                else wet = d / (1.0f + std::abs(d));
                v = v * (1.0f - distMix) + wet * distMix;
            }

            chorusBuf[chIdx] = v;
            float vL = v, vR = v;
            if (chMix > 0.001f) {
                chPhase += 2.0f * 3.14159265f * chRate / sr;
                if (chPhase > 6.2831853f) chPhase -= 6.2831853f;
                float mod = (0.018f * sr) + std::sin(chPhase) * chDepthSamples;
                float chWet = readCircular(chorusBuf, chIdx, mod);
                vL = v * (1.0f - chMix * 0.35f) + chWet * chMix;
                vR = v * (1.0f - chMix * 0.35f) + chWet * chMix;
            }
            chIdx = (chIdx + 1) % static_cast<int>(chorusBuf.size());

            doublerBufL[dblIdx] = vL;
            doublerBufR[dblIdx] = vR;
            if (dblMix > 0.001f) {
                dblPhase += 2.0f * 3.14159265f * 0.5f / sr;
                if (dblPhase > 6.2831853f) dblPhase -= 6.2831853f;
                float dL = readCircular(doublerBufL, dblIdx, dblWidthSamp * 0.75f + std::sin(dblPhase) * 20.0f);
                float dR = readCircular(doublerBufR, dblIdx, dblWidthSamp * 1.15f - std::cos(dblPhase) * 24.0f);
                vL = vL * (1.0f - dblMix * 0.3f) + dL * dblMix * 0.85f;
                vR = vR * (1.0f - dblMix * 0.3f) + dR * dblMix * 0.85f;
            }
            dblIdx = (dblIdx + 1) % static_cast<int>(doublerBufL.size());

            int dRead = (dlyIdx - dlySamples + static_cast<int>(delayBufL.size())) % static_cast<int>(delayBufL.size());
            float tapL = delayToneL.process(delayBufL[dRead]);
            float tapR = delayToneR.process(delayBufR[dRead]);
            delayBufL[dlyIdx] = vL + tapR * dlyFb;
            delayBufR[dlyIdx] = vR + tapL * dlyFb;
            dlyIdx = (dlyIdx + 1) % static_cast<int>(delayBufL.size());
            vL += tapL * dlyMix;
            vR += tapR * dlyMix;

            if (revMix > 0.001f) {
                float revIn = (vL + vR) * 0.015f;
                float rL = 0.0f, rR = 0.0f;
                for (int c = 0; c < 4; ++c) {
                    int iL = combIdxL[c], iR = combIdxR[c];
                    float outCL = combL[c][iL], outCR = combR[c][iR];
                    combLpL[c] = outCL * (1.0f - revDamp) + combLpL[c] * revDamp;
                    combLpR[c] = outCR * (1.0f - revDamp) + combLpR[c] * revDamp;
                    combL[c][iL] = revIn + combLpL[c] * revRoom;
                    combR[c][iR] = revIn + combLpR[c] * revRoom;
                    combIdxL[c] = (iL + 1) % static_cast<int>(combL[c].size());
                    combIdxR[c] = (iR + 1) % static_cast<int>(combR[c].size());
                    rL += outCL; rR += outCR;
                }
                for (int a = 0; a < 2; ++a) {
                    int iL = apIdxL[a], iR = apIdxR[a];
                    float bL = apL[a][iL], bR = apR[a][iR];
                    apL[a][iL] = rL + bL * 0.5f; rL = bL - rL;
                    apR[a][iR] = rR + bR * 0.5f; rR = bR - rR;
                    apIdxL[a] = (iL + 1) % static_cast<int>(apL[a].size());
                    apIdxR[a] = (iR + 1) % static_cast<int>(apR[a].size());
                }
                vL = vL * (1.0f - revMix * 0.25f) + rL * revMix * 0.55f;
                vR = vR * (1.0f - revMix * 0.25f) + rR * revMix * 0.55f;
            }

            float beatSample = beatOn ? nextBeatSample(bpm) * beatVol : 0.0f;
            float mixL = (vL * monGain + beatSample) * masterBoost;
            float mixR = (vR * monGain + beatSample) * masterBoost;

            if (limiterOn) {
                mixL = std::tanh(mixL * 0.9f);
                mixR = std::tanh(mixR * 0.9f);
            }

            maxOut = std::max(maxOut, std::max(std::abs(mixL), std::abs(mixR)));
            outStereo[2 * i] = mixL;
            outStereo[2 * i + 1] = mixR;
        }

        p.inPeak.store(maxIn);
        p.outPeak.store(maxOut);
    }

private:
    struct Grain { bool active = false; float center = 0; float halfLen = 240; float pos = 0; };

    float sr = 48000.0f;
    std::vector<float> ring, anaBuf, dsBuf;
    uint64_t totalWritten = 0;
    int anaCount = 0;
    float gateEnv = 1.0f, autoRatio = 1.0f, smoothedRatio = 1.0f, periodSamples = 240.0f;
    bool voiced = false;
    float voicedEnv = 0.0f, readAnchor = 0.0f, samplesUntilGrain = 0.0f;
    std::array<Grain, 6> grains;

    Biquad hpf, eqLow, eqMid, eqHigh, radioBp, enhHp, enhPresence, delayToneL, delayToneR;
    float compEnv = 0.0f;

    std::vector<float> chorusBuf, doublerBufL, doublerBufR, de
