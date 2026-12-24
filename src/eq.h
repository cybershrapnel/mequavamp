// MEQUAVAMP - 10-band software equalizer (RBJ biquads, Winamp band layout)
#pragma once

class EqBank {
public:
    static const int BANDS = 10;
    static const float MAX_GAIN_DB;

    EqBank() { computeAll(); }

    void setRate(int hz);              // recomputes coefficients, resets state
    void setGain(int band, float db);  // clamped to +-MAX_GAIN_DB
    float gain(int band) const { return gains_[band]; }
    void setEnabled(bool e) { enabled_ = e; }
    bool enabled() const { return enabled_; }
    void setFlat();                    // all gains to 0
    bool isFlat() const;

    // In-place stereo processing. No-op when disabled or flat.
    void process(float* stereo, int frames);

    static const float* freqs() { return freqs_; }

private:
    struct Coeffs { double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
    Coeffs c_[BANDS];
    double state_[BANDS][2][4]; // x1, x2, y1, y2 per band per channel
    float gains_[BANDS] = {0};
    bool enabled_ = false;
    int rate_ = 44100;

    static const float freqs_[BANDS];
    void computeBand(int i);
    void computeAll();
};
