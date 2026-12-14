#pragma once

// PostProcessCore/Fft.h - a small radix-2 Cooley-Tukey FFT (power-of-two lengths
// only). Used by the lens model (|FFT(aperture)|^2, the diffraction PSF) and by the
// CPU backend's lens-PSF bloom (image * PSF by the convolution theorem). Host-only.

#include <complex>
#include <cstddef>
#include <utility>
#include <vector>

namespace bhr::post {

using Cplx = std::complex<float>;

inline constexpr bool IsPow2(size_t n) { return n != 0 && (n & (n - 1)) == 0; }

inline size_t NextPow2(size_t n)
{
    size_t p = 1;
    while (p < n) p <<= 1;
    return p;
}

// In-place, iterative, decimation-in-time. `sign` = -1 forward, +1 inverse; no
// normalization in either direction (an inverse after a forward scales by n).
// `stride` walks a column of a row-major grid without copying it.
inline void Fft1D(Cplx* a, size_t n, int sign, size_t stride = 1)
{
    for (size_t i = 1, j = 0; i < n; ++i)
    {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i * stride], a[j * stride]);
    }
    for (size_t len = 2; len <= n; len <<= 1)
    {
        // Twiddles from a double-precision angle: the float recurrence drifts on long rows.
        const double ang = sign * 6.283185307179586 / static_cast<double>(len);
        const Cplx   wlen(static_cast<float>(std::cos(ang)), static_cast<float>(std::sin(ang)));
        for (size_t i = 0; i < n; i += len)
        {
            Cplx w(1.0f, 0.0f);
            for (size_t k = 0; k < len / 2; ++k)
            {
                Cplx& p = a[(i + k) * stride];
                Cplx& q = a[(i + k + len / 2) * stride];
                const Cplx u = p, v = q * w;
                p = u + v;
                q = u - v;
                w *= wlen;
            }
        }
    }
}

// 2D FFT of a row-major nx*ny grid in place: every row, then every column.
// `parallelFor(count, fn)` runs fn(i) for i in [0,count) (any schedule; the rows
// and the columns are each independent).
template<class ParallelForFn>
void Fft2D(std::vector<Cplx>& grid, size_t nx, size_t ny, int sign, ParallelForFn&& parallelFor)
{
    parallelFor(ny, [&](size_t y) { Fft1D(grid.data() + y * nx, nx, sign); });
    parallelFor(nx, [&](size_t x) { Fft1D(grid.data() + x, ny, sign, nx); });
}

} // namespace bhr::post
