#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <string>
#include <vector>

namespace bench {
struct Spectrum {
    double binHz = 0, rate = 0;
    int peak = 0, count = 0;
    std::vector<float> db;
};

// 077-0886-02 pp. 54-59. Use the central record, not the source settings.
// For shorter solver records, zero pad without increasing the Nyquist limit.
inline Spectrum spectrum(const std::vector<float>& x, const std::vector<float>& y,
                         double span, const std::string& window) {
    constexpr int n = 2048;
    constexpr double tau = 6.283185307179586;
    Spectrum out;
    if (x.size()!=y.size() || x.size()<16 || !(span>0)) return out;
    int m = std::min(n,int(x.size())), start = (int(x.size())-m)/2;
    for (size_t i=1;i<x.size();++i) if (x[i]<=x[i-1]) return out;
    const double step = (x[start+m-1]-x[start])/double(m-1);
    out.count = m;
    out.rate = 1/(step*span);
    out.binHz = out.rate/n;
    std::array<std::complex<double>,n> a{};
    // Separate DC before applying the window. Padding a constant record
    // otherwise produces a false non-zero peak in the first few bins.
    double gain = 0, dc = 0;
    int j = start;
    for (int i=0;i<m;++i) {
        // Solver ticks need not align with display bin boundaries.
        const double at = x[start]+step*i;
        while (j<start+m-2 && x[j+1]<at) ++j;
        const double v = y[j]+(y[j+1]-y[j])*((at-x[j])/(x[j+1]-x[j]));
        a[i] = v;
        dc += v/m;
    }
    for (int i=0;i<m;++i) {
        double t = tau*i/m, w = 1;
        if (window=="Hanning") w = .5-.5*std::cos(t);
        if (window=="Flattop") w = .21557895-.41663158*std::cos(t)+.277263158*std::cos(2*t)
                                      -.083578947*std::cos(3*t)+.006947368*std::cos(4*t);
        a[i] = w*(a[i]-dc);
        gain += w;
    }
    for (int i=1,r=0;i<n;++i) {
        int bit = n/2;
        while (r & bit) { r ^= bit; bit >>= 1; }
        r ^= bit;
        if (r>i) std::swap(a[r],a[i]);
    }
    for (int half=1;half<n;half*=2) {
        auto delta = std::polar(1.,-tau/(2*half));
        for (int i=0;i<n;i+=half*2) {
            std::complex<double> w = 1;
            for (int k=i;k<i+half;++k) {
                auto v = w*a[k+half];
                a[k+half] = a[k]-v;
                a[k] += v;
                w *= delta;
            }
        }
    }
    a[0] = dc*gain;
    out.db.reserve(n/2+1);
    for (int i=0;i<=n/2;++i) {
        const double rms = std::abs(a[i]) / gain * (i && i<n/2 ? std::sqrt(2.) : 1.);
        out.db.push_back(float(20*std::log10(std::max(1e-9,rms))));
        if (out.db.back()>out.db[out.peak]) out.peak = i;
    }
    return out;
}
} // namespace bench
