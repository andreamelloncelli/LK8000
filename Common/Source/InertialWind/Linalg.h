/*
   LK8000 Tactical Flight Computer -  WWW.LK8000.IT
   Released under GNU/GPL License v.2 or later
   See CREDITS.TXT file for authors and copyrights
*/

// Small fixed-size matrices for the wind filter: no heap, no exceptions.

#ifndef INERTIALWIND_LINALG_H
#define INERTIALWIND_LINALG_H

#include <array>
#include <cmath>

namespace inertial_wind {

template <int R, int C>
struct Mat {
  std::array<double, R * C> a{};

  constexpr double& operator()(int r, int c) noexcept { return a[r * C + c]; }
  constexpr const double& operator()(int r, int c) const noexcept { return a[r * C + c]; }
};

template <int N>
constexpr Mat<N, N> Identity() noexcept {
  Mat<N, N> m;
  for (int i = 0; i < N; ++i) {
    m(i, i) = 1.0;
  }
  return m;
}

template <int R, int K, int C>
constexpr Mat<R, C> operator*(const Mat<R, K>& x, const Mat<K, C>& y) noexcept {
  Mat<R, C> out;
  for (int i = 0; i < R; ++i) {
    for (int j = 0; j < C; ++j) {
      double s = 0.0;
      for (int k = 0; k < K; ++k) {
        s += x(i, k) * y(k, j);
      }
      out(i, j) = s;
    }
  }
  return out;
}

template <int R, int C>
constexpr Mat<R, C> operator+(const Mat<R, C>& x, const Mat<R, C>& y) noexcept {
  Mat<R, C> out;
  for (int i = 0; i < R * C; ++i) {
    out.a[i] = x.a[i] + y.a[i];
  }
  return out;
}

template <int R, int C>
constexpr Mat<R, C> operator-(const Mat<R, C>& x, const Mat<R, C>& y) noexcept {
  Mat<R, C> out;
  for (int i = 0; i < R * C; ++i) {
    out.a[i] = x.a[i] - y.a[i];
  }
  return out;
}

template <int R, int C>
constexpr Mat<C, R> Transpose(const Mat<R, C>& x) noexcept {
  Mat<C, R> out;
  for (int i = 0; i < R; ++i) {
    for (int j = 0; j < C; ++j) {
      out(j, i) = x(i, j);
    }
  }
  return out;
}

template <int R, int C>
bool AllFinite(const Mat<R, C>& x) noexcept {
  for (double v : x.a) {
    if (!std::isfinite(v)) {
      return false;
    }
  }
  return true;
}

}  // namespace inertial_wind

#endif  // INERTIALWIND_LINALG_H
