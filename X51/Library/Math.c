// Mathematics, by argument reduction and short series.
#include <math.h>
#include <stdint.h>

double fabs(double x) { return x < 0 ? -x : x; }
double floor(double x) {
    if (fabs(x) >= 4503599627370496.0) return x;
    double shifted = x + (x < 0 ? -4503599627370496.0 : 4503599627370496.0), whole = shifted - (x < 0 ? -4503599627370496.0 : 4503599627370496.0);
    return whole > x ? whole - 1 : whole;
}
double ceil(double x) { return -floor(-x); }
double fmod(double x, double y) {
    if (y == 0) return 0;
    double quotient = x / y;
    return x - y * (quotient < 0 ? ceil(quotient) : floor(quotient));
}

typedef union { double value; uint64_t bits; } DoubleBits;

double sqrt(double x) {
    if (!(x > 0)) return x == 0 ? 0 : (x - x) / (x - x);
    DoubleBits guess = { x };
    guess.bits = (guess.bits >> 1) + 0x1FF8000000000000ull;
    double root = guess.value;
    for (int step = 0; step < 5; step++) root = 0.5 * (root + x / root);
    return root;
}

// sine and cosine of |x| <= pi/4
static double sineSeries(double x) {
    double square = x * x;
    return x * (1 + square * (-1.0 / 6 + square * (1.0 / 120 + square * (-1.0 / 5040 + square * (1.0 / 362880 + square * (-1.0 / 39916800 + square / 6227020800.0))))));
}
static double cosineSeries(double x) {
    double square = x * x;
    return 1 + square * (-0.5 + square * (1.0 / 24 + square * (-1.0 / 720 + square * (1.0 / 40320 + square * (-1.0 / 3628800 + square * (1.0 / 479001600 - square / 87178291200.0))))));
}
static double quarterTurn(double x, int quarters) {
    double turns = floor(x / (M_PI / 2) + 0.5);
    double rest = (x - turns * 1.57079632673412561417) - turns * 6.07710050650619224932e-11;
    int quarter = ((int)fmod(turns, 4) + 4 + quarters) & 3;
    double value = quarter & 1 ? cosineSeries(rest) : sineSeries(rest);
    return quarter & 2 ? -value : value;
}
double sin(double x) { return quarterTurn(x, 0); }
double cos(double x) { return quarterTurn(x, 1); }
double tan(double x) { return sin(x) / cos(x); }

double atan(double x) {
    if (x < 0) return -atan(-x);
    if (x > 1) return M_PI / 2 - atan(1 / x);
    double offset = 0;
    if (x > 0.4142135623730951) { x = (x - 1) / (x + 1); offset = M_PI / 4; }
    // halve the angle once more, then the series
    x = x / (1 + sqrt(1 + x * x));
    double square = x * x, sum = 0;
    for (int term = 23; term > 0; term -= 2) sum = 1.0 / term - square * sum;
    return offset + 2 * x * sum;
}
double atan2(double y, double x) {
    if (x > 0) return atan(y / x);
    if (x < 0) return y < 0 ? atan(y / x) - M_PI : atan(y / x) + M_PI;
    return y > 0 ? M_PI / 2 : y < 0 ? -M_PI / 2 : 0;
}

#define NATURAL_LOG_OF_2 0.69314718055994530942
double exp(double x) {
    if (x > 709.7) return 1e308 * 10;
    if (x < -745) return 0;
    double power = floor(x / NATURAL_LOG_OF_2 + 0.5), rest = x - power * NATURAL_LOG_OF_2, sum = 1;
    for (int term = 14; term > 0; term--) sum = 1 + rest * sum / term;
    int exponent = (int)power;
    while (exponent < -1000) { sum *= 9.33263618503218878990e-302; exponent += 1000; }
    DoubleBits scale = { 0 };
    if (exponent > 1023) { sum *= 2; exponent--; }
    scale.bits = (uint64_t)(exponent + 1023) << 52;
    return sum * scale.value;
}
double log(double x) {
    if (!(x > 0)) return x == 0 ? -1e308 * 10 : (x - x) / (x - x);
    DoubleBits number = { x };
    int exponent = (int)(number.bits >> 52) - 1023;
    number.bits = (number.bits & 0xFFFFFFFFFFFFFull) | 0x3FF0000000000000ull;
    double mantissa = number.value;
    if (mantissa > 1.4142135623730951) { mantissa /= 2; exponent++; }
    double ratio = (mantissa - 1) / (mantissa + 1), square = ratio * ratio, sum = 0;
    for (int term = 21; term > 0; term -= 2) sum = 1.0 / term + square * sum;
    return 2 * ratio * sum + exponent * NATURAL_LOG_OF_2;
}
double log10(double x) { return log(x) / 2.30258509299404568402; }
double pow(double x, double y) {
    if (y == floor(y) && fabs(y) < 1024) {
        double result = 1, factor = x;
        for (int remaining = (int)fabs(y); remaining; remaining >>= 1, factor *= factor) if (remaining & 1) result *= factor;
        return y < 0 ? 1 / result : result;
    }
    return x == 0 ? 0 : exp(y * log(x));
}
