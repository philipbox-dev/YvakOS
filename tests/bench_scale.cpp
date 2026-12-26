#include "ui/blit.hpp"
#include <chrono>
#include <cstdio>
#include <vector>
using namespace yvak;
using namespace yvak::ui;
int main() {
  std::vector<u32> a(3840 * 2160), b(1920 * 1080);
  for (unsigned i = 0; i < a.size(); i++)
    a[i] = 0xff000000 | i;
  volatile int width = 3840;
  for (int k = 0; k < 6; k++) {
    auto t = std::chrono::steady_clock::now();
    i64 step = ((i64)width << 16) / 1920;
    for (int n = 0; n < 100; n++)
      for (int y = 0; y < 1080; y++) {
        u32 *o = b.data() + 1920 * y, *s = a.data() + y * 7680;
        if (k % 2)
          blit::nearestRow(o, s, 1920, 0, step);
        else
          for (int i = 0; i < 1920; i++)
            o[i] = over(o[i], s[(i * step) >> 16]);
      }
    printf("%d %.3f ms %x\n", k,
           std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - t)
                   .count() /
               100,
           b.back());
  }
}
