// ЫвакОС - минимальная плавающая математика для инференса.
//
// В ядре нет libm, а нужно ровно четыре функции: корень (для RMSNorm и
// масштаба внимания), экспонента (softmax и SiLU) и синус с косинусом (RoPE).
// Всё считается на SSE, поэтому этот заголовок включается только из ai/.
#pragma once
#include "../types.h"

namespace yvak::ai {

// Корень бесплатный: у SSE есть отдельная команда.
inline float sqrtf_(float x) {
    float r;
    asm("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}

namespace detail {

// Битовые фокусы: собрать float по показателю степени двойки.
inline float pow2i(int n) {
    if (n < -126) return 0.0f;
    if (n >  127) return 3.4028235e38f;
    union { u32 u; float f; } v;
    v.u = static_cast<u32>(n + 127) << 23;
    return v.f;
}

} // namespace detail

// e^x. Раскладываем как 2^(x*log2(e)): целую часть степени собираем битами,
// дробную считаем многочленом пятой степени по минимаксным коэффициентам.
// Относительная точность около 1e-7 - для softmax и SiLU с большим запасом.
inline float expf_(float x) {
    if (x > 88.0f)  return 3.4028235e38f;
    if (x < -88.0f) return 0.0f;

    constexpr float LOG2E = 1.44269504088896341f;
    float t = x * LOG2E;
    int   n = static_cast<int>(t >= 0.0f ? t + 0.5f : t - 0.5f);   // округление к ближайшему
    float f = t - static_cast<float>(n);                            // остаток в [-0.5, 0.5]

    // 2^f = 1 + f*(c1 + f*(c2 + ...)), схема Горнера.
    // Коэффициенты это ln(2)^k / k!: 0.693147, 0.240227, 0.055504, 0.009618,
    // 0.001333. Легко ошибиться на порядок - тогда expf_(1) даёт 2.07 вместо
    // 2.718, softmax разъезжается, а модель отвечает мусором. Ловится тестом
    // tests/test_ai.cpp.
    float q = 0.0013333558f;
    q = q * f + 0.0096181291f;
    q = q * f + 0.0555041087f;
    q = q * f + 0.2402265069f;
    q = q * f + 0.6931471805f;
    q = q * f + 1.0f;
    return q * detail::pow2i(n);
}

namespace detail {

// Синус на [-pi/4, pi/4] и косинус на том же отрезке, многочленами.
inline double sinPoly(double x) {
    double x2 = x * x;
    return x * (1.0 + x2 * (-1.66666666666666324e-01 +
                 x2 * ( 8.33333333332248946e-03 +
                 x2 * (-1.98412698298579493e-04 +
                 x2 * ( 2.75573137070700676e-06 +
                 x2 * (-2.50507602534068634e-08))))));
}

inline double cosPoly(double x) {
    double x2 = x * x;
    return 1.0 + x2 * (-5.00000000000000000e-01 +
           x2 * ( 4.16666666666665929e-02 +
           x2 * (-1.38888888888730564e-03 +
           x2 * ( 2.48015872888517045e-05 +
           x2 * (-2.75573141792967388e-07)))));
}

} // namespace detail

// Синус и косинус разом: RoPE всегда просит оба для одного угла.
//
// Приведение аргумента делается в double. Это не роскошь: угол здесь равен
// позиции токена, умноженной на частоту, и доходит до сотен радиан. В float
// на таком аргументе теряется половина значащих цифр, и повороты уезжают.
inline void sincosf_(float angle, float& s, float& c) {
    constexpr double PI_2 = 1.57079632679489661923;   // pi/2
    double x = static_cast<double>(angle);

    double k = x * (1.0 / PI_2);
    long long q = static_cast<long long>(k >= 0 ? k + 0.5 : k - 0.5);
    x -= static_cast<double>(q) * PI_2;               // теперь x в [-pi/4, pi/4]

    double sp = detail::sinPoly(x);
    double cp = detail::cosPoly(x);

    switch (static_cast<int>(q & 3)) {
        case 0:  s = static_cast<float>(sp);  c = static_cast<float>(cp);  break;
        case 1:  s = static_cast<float>(cp);  c = static_cast<float>(-sp); break;
        case 2:  s = static_cast<float>(-sp); c = static_cast<float>(-cp); break;
        default: s = static_cast<float>(-cp); c = static_cast<float>(sp);  break;
    }
}

// x^y нужен ровно в одном месте (частоты RoPE), причём с целой сеткой
// показателей, поэтому обходимся логарифмом и экспонентой в double.
inline double logd(double x) {
    // Разложение на мантиссу и порядок, дальше ряд по (m-1)/(m+1).
    union { double d; u64 u; } v; v.d = x;
    int e = static_cast<int>((v.u >> 52) & 0x7FF) - 1023;
    v.u = (v.u & 0x000FFFFFFFFFFFFFull) | (1023ull << 52);
    double m = v.d;                       // m в [1, 2)
    if (m > 1.4142135623730951) { m *= 0.5; e += 1; }
    double z = (m - 1.0) / (m + 1.0);
    double z2 = z * z;
    double sum = z * (2.0 + z2 * (0.666666666666666667 +
                 z2 * (0.4 + z2 * (0.285714285714285714 +
                 z2 * (0.222222222222222222 + z2 * 0.181818181818181818)))));
    return sum + static_cast<double>(e) * 0.693147180559945309;
}

inline double expd(double x) {
    // e^x = 2^n * e^r, |r| <= 0.5*ln2
    constexpr double LN2 = 0.693147180559945309;
    double t = x / LN2;
    long long n = static_cast<long long>(t >= 0 ? t + 0.5 : t - 0.5);
    double r = x - static_cast<double>(n) * LN2;
    double p = 1.0 + r * (1.0 + r * (0.5 + r * (0.166666666666666667 +
               r * (0.0416666666666666667 + r * (0.00833333333333333333 +
               r * 0.00138888888888888889)))));
    union { double d; u64 u; } v;
    long long ex = n + 1023;
    if (ex <= 0)    return 0.0;
    if (ex >= 2047) return 1.7976931348623157e308;
    v.u = static_cast<u64>(ex) << 52;
    return p * v.d;
}

inline double powd(double base, double e) { return expd(e * logd(base)); }

} // namespace yvak::ai
