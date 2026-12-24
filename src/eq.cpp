#include "eq.h"
#include <cmath>
#include <cstring>

const float EqBank::MAX_GAIN_DB = 12.0f;

// Winamp's band layout: low shelf, 8 peaking, high shelf.
const float EqBank::freqs_[EqBank::BANDS] = {
    60.0f, 170.0f, 310.0f, 600.0f, 1000.0f, 3000.0f, 6000.0f, 12000.0f, 14000.0f, 16000.0f
};

static const double PI_D = 3.14159265358979323846;

void EqBank::setRate(int hz) {
    if (hz <= 0) hz = 44100;
    rate_ = hz;
    computeAll();
    std::memset(state_, 0, sizeof(state_));
}

void EqBank::setGain(int band, float db) {
    if (band < 0 || band >= BANDS) return;
    if (db < -MAX_GAIN_DB) db = -MAX_GAIN_DB;
    if (db > MAX_GAIN_DB) db = MAX_GAIN_DB;
    gains_[band] = db;
    computeBand(band);
}

void EqBank::setFlat() {
    for (int i = 0; i < BANDS; i++) gains_[i] = 0;
    computeAll();
}

bool EqBank::isFlat() const {
    for (int i = 0; i < BANDS; i++)
        if (gains_[i] != 0.0f) return false;
    return true;
}

void EqBank::computeAll() {
    for (int i = 0; i < BANDS; i++) computeBand(i);
}

void EqBank::computeBand(int i) {
    const double f0 = freqs_[i];
    const double A = std::pow(10.0, gains_[i] / 40.0);
    const double w0 = 2.0 * PI_D * f0 / (double)rate_;
    const double cw = std::cos(w0), sw = std::sin(w0);
    Coeffs& c = c_[i];

    if (i == 0) {
        // RBJ low shelf (S = 1)
        const double al = sw / 2.0 * std::sqrt(2.0);
        const double sq = 2.0 * std::sqrt(A) * al;
        const double b0 = A * ((A + 1) - (A - 1) * cw + sq);
        const double b1 = 2 * A * ((A - 1) - (A + 1) * cw);
        const double b2 = A * ((A + 1) - (A - 1) * cw - sq);
        const double a0 = (A + 1) + (A - 1) * cw + sq;
        const double a1 = -2 * ((A - 1) + (A + 1) * cw);
        const double a2 = (A + 1) + (A - 1) * cw - sq;
        c.b0 = b0 / a0; c.b1 = b1 / a0; c.b2 = b2 / a0; c.a1 = a1 / a0; c.a2 = a2 / a0;
    } else if (i == BANDS - 1) {
        // RBJ high shelf (S = 1)
        const double al = sw / 2.0 * std::sqrt(2.0);
        const double sq = 2.0 * std::sqrt(A) * al;
        const double b0 = A * ((A + 1) + (A - 1) * cw + sq);
        const double b1 = -2 * A * ((A - 1) + (A + 1) * cw);
        const double b2 = A * ((A + 1) + (A - 1) * cw - sq);
        const double a0 = (A + 1) - (A - 1) * cw + sq;
        const double a1 = 2 * ((A - 1) - (A + 1) * cw);
        const double a2 = (A + 1) - (A - 1) * cw - sq;
        c.b0 = b0 / a0; c.b1 = b1 / a0; c.b2 = b2 / a0; c.a1 = a1 / a0; c.a2 = a2 / a0;
    } else {
        // RBJ peaking, Q = 1
        const double al = sw / 2.0;
        const double b0 = 1 + al * A;
        const double b1 = -2 * cw;
        const double b2 = 1 - al * A;
        const double a0 = 1 + al / A;
        const double a1 = -2 * cw;
        const double a2 = 1 - al / A;
        c.b0 = b0 / a0; c.b1 = b1 / a0; c.b2 = b2 / a0; c.a1 = a1 / a0; c.a2 = a2 / a0;
    }
}

void EqBank::process(float* s, int frames) {
    if (!enabled_ || isFlat()) return; // transparent passthrough
    for (int f = 0; f < frames; f++) {
        for (int ch = 0; ch < 2; ch++) {
            double x = s[f * 2 + ch];
            for (int b = 0; b < BANDS; b++) {
                const Coeffs& c = c_[b];
                double* st = state_[b][ch];
                const double y = c.b0 * x + c.b1 * st[0] + c.b2 * st[1]
                                 - c.a1 * st[2] - c.a2 * st[3];
                st[1] = st[0]; st[0] = x;
                st[3] = st[2]; st[2] = y;
                x = y;
            }
            // gentle soft-clip above full scale (only reached with boosts)
            if (x > 1.0) x = 1.0 + (x - 1.0) / (1.0 + (x - 1.0) * 0.7);
            else if (x < -1.0) x = -1.0 + (x + 1.0) / (1.0 + (-x - 1.0) * 0.7);
            s[f * 2 + ch] = (float)x;
        }
    }
}
