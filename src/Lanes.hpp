#pragma once
// Four floats or two doubles at a time (NEON or SSE2, through the compiler's own vector types). Every
// operation is the ordinary one, rounded as usual: nothing here is approximate or fused.
#include <cstdint>
#include <cstring>

namespace lanes {

typedef float F4 __attribute__((vector_size(16)));
typedef double D2 __attribute__((vector_size(16)));
typedef int32_t I4 __attribute__((vector_size(16)));
typedef int64_t L2 __attribute__((vector_size(16)));

#ifdef __clang__
#define SKL_SHUFFLE(a, b, i, j, k, l) __builtin_shufflevector(a, b, i, j, k, l)
#else
#define SKL_SHUFFLE(a, b, i, j, k, l) __builtin_shuffle(a, b, lanes::I4{i, j, k, l})
#endif

inline F4 all(float v) { return F4{v, v, v, v}; }
inline F4 load(const float* p) {
	F4 v;
	std::memcpy(&v, p, sizeof(v));
	return v;
}
// `m` is what a comparison gives (each compiler has its own type for it).
template <typename M>
inline F4 pick(M m, F4 yes, F4 no) { return (F4) (((I4) m & (I4) yes) | (~(I4) m & (I4) no)); }
template <typename M>
inline D2 pick(M m, D2 yes, D2 no) { return (D2) (((L2) m & (L2) yes) | (~(L2) m & (L2) no)); }

// Rows to columns.
inline void turn(F4 v[4]) {
	F4 ac = SKL_SHUFFLE(v[0], v[2], 0, 4, 1, 5), AC = SKL_SHUFFLE(v[0], v[2], 2, 6, 3, 7);
	F4 bd = SKL_SHUFFLE(v[1], v[3], 0, 4, 1, 5), BD = SKL_SHUFFLE(v[1], v[3], 2, 6, 3, 7);
	v[0] = SKL_SHUFFLE(ac, bd, 0, 4, 1, 5);
	v[1] = SKL_SHUFFLE(ac, bd, 2, 6, 3, 7);
	v[2] = SKL_SHUFFLE(AC, BD, 0, 4, 1, 5);
	v[3] = SKL_SHUFFLE(AC, BD, 2, 6, 3, 7);
}

} // namespace lanes
