#pragma once
// pffft, and Rack's dsp::RealFFT built on it, needs every buffer it reads or writes to start on a
// 16-byte boundary. On Intel Macs and PCs (SSE) a misaligned one crashes the whole of Rack; Apple
// Silicon (NEON) doesn't mind, so the bug never shows on an M-series Mac. That is how PV SYNTH
// 2.3.0-2.4.0 crashed on every WAV load on Intel (spacekidlabs-vcv#1, #2).
//
// Rules:
// - Every FFT call in src/ goes through the skl:: functions below, never straight to pffft_* or
//   RealFFT::rfft/irfft. scripts/check_fft.sh fails on a raw call (run by `make check-fft`).
// - Use pffft_aligned_malloc'd buffers or alignas(16) arrays, never a plain float array inside a
//   struct: its place in the struct decides its alignment.
// - Shipped builds: the check costs nothing. Test builds pass -DSKL_CHECK_FFT_ALIGN, which stops
//   with the file and line on any misaligned pointer, on any Mac, so tests on our Mac catch what
//   only Intel would crash on.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <pffft.h>

namespace skl {

inline void fftAligned(std::initializer_list<const void*> ptrs, const char* file, int line) {
#ifdef SKL_CHECK_FFT_ALIGN
	for (const void* p : ptrs) {
		if ((uintptr_t) p & 15) {
			std::fprintf(stderr, "%s:%d: FFT buffer not 16-byte aligned: %p\n", file, line, p);
			std::abort();
		}
	}
#else
	(void) ptrs;
	(void) file;
	(void) line;
#endif
}

// rack::dsp::RealFFT (a template so this header doesn't need rack.hpp)
template <class F>
inline void rfftChecked(F& fft, const float* in, float* out, const char* file, int line) {
	fftAligned({in, out}, file, line);
	fft.rfft(in, out);
}
template <class F>
inline void irfftChecked(F& fft, const float* in, float* out, const char* file, int line) {
	fftAligned({in, out}, file, line);
	fft.irfft(in, out);
}

inline void pffftTransformChecked(PFFFT_Setup* s, const float* in, float* out, float* work,
	pffft_direction_t dir, const char* file, int line) {
	fftAligned({in, out, work}, file, line);
	pffft_transform(s, in, out, work, dir);
}
inline void pffftTransformOrderedChecked(PFFFT_Setup* s, const float* in, float* out, float* work,
	pffft_direction_t dir, const char* file, int line) {
	fftAligned({in, out, work}, file, line);
	pffft_transform_ordered(s, in, out, work, dir);
}
inline void pffftZconvolveAccumulateChecked(PFFFT_Setup* s, const float* a, const float* b, float* ab,
	float scaling, const char* file, int line) {
	fftAligned({a, b, ab}, file, line);
	pffft_zconvolve_accumulate(s, a, b, ab, scaling);
}

}  // namespace skl

// Use these: same arguments as the raw call (the FFT object / setup first).
#define SKL_RFFT(fft, in, out) skl::rfftChecked(fft, in, out, __FILE__, __LINE__)
#define SKL_IRFFT(fft, in, out) skl::irfftChecked(fft, in, out, __FILE__, __LINE__)
#define SKL_PFFFT_TRANSFORM(s, in, out, work, dir) skl::pffftTransformChecked(s, in, out, work, dir, __FILE__, __LINE__)
#define SKL_PFFFT_TRANSFORM_ORDERED(s, in, out, work, dir) \
	skl::pffftTransformOrderedChecked(s, in, out, work, dir, __FILE__, __LINE__)
#define SKL_PFFFT_ZCONVOLVE_ACCUMULATE(s, a, b, ab, scaling) \
	skl::pffftZconvolveAccumulateChecked(s, a, b, ab, scaling, __FILE__, __LINE__)
