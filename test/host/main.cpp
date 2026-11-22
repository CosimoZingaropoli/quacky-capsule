#include <cstdio>
#include <cstring>

#include "qk_test.h"

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int ran = 0;
  for (const qk_test::Case& c : qk_test::cases()) {
    if (filter && !std::strstr(c.name, filter)) continue;
    const int before = qk_test::failures();
    c.run();
    ++ran;
    std::printf("%s %s\n", qk_test::failures() == before ? "ok  " : "NO  ", c.name);
  }
  std::printf("\n%d prove, %d controlli non riusciti\n", ran, qk_test::failures());
  return qk_test::failures() ? 1 : 0;
}
