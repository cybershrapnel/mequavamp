// MEQUAVAMP - small iterative radix-2 FFT for the spectrum analyzer
#pragma once
#include <vector>
#include <cmath>
#include <algorithm>

struct FFT1 {
    int n = 0;
    std::vector<double> cosT, sinT;
    std::vector<int> rev;

    void init(int n_) {
        n = n_;
        rev.assign(n, 0);
        int bits = 0;
        while ((1 << bits) < n) bits++;
        for (int i = 0; i < n; i++) {
            int r = 0;
            for (int b = 0; b < bits; b++)
                if ((i >> b) & 1) r |= 1 << (bits - 1 - b);
            rev[i] = r;
        }
        const double PI2 = 3.14159265358979323846 * 2.0;
        cosT.assign(n / 2, 0.0);
        sinT.assign(n / 2, 0.0);
        for (int i = 0; i < n / 2; i++) {
            double a = -PI2 * (double)i / (double)n;
            cosT[i] = std::cos(a);
            sinT[i] = std::sin(a);
        }
    }

    void forward(std::vector<double>& re, std::vector<double>& im) {
        if ((int)re.size() != n) { re.assign(n, 0.0); im.assign(n, 0.0); }
        for (int i = 0; i < n; i++) {
            int j = rev[i];
            if (j > i) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        for (int len = 2; len <= n; len <<= 1) {
            int half = len >> 1;
            int step = n / len;
            for (int i = 0; i < n; i += len) {
                for (int j = 0; j < half; j++) {
                    int a = i + j, b = a + half;
                    int t = j * step;
                    double wr = cosT[t], wi = sinT[t];
                    double xr = re[b] * wr - im[b] * wi;
                    double xi = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - xr;
                    im[b] = im[a] - xi;
                    re[a] += xr;
                    im[a] += xi;
                }
            }
        }
    }
};
