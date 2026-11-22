// Prove sul PC: un banco minimo, senza librerie esterne.
#pragma once

#include <cstdio>
#include <cstring>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace qk_test {

struct Case {
  const char* name;
  void (*run)();
};

inline std::vector<Case>& cases() {
  static std::vector<Case> all;
  return all;
}

struct Registrar {
  Registrar(const char* name, void (*run)()) { cases().push_back({name, run}); }
};

inline int& failures() {
  static int count = 0;
  return count;
}

inline void fail(const char* file, int line, const std::string& what) {
  ++failures();
  std::printf("    NON RIUSCITA %s:%d  %s\n", file, line, what.c_str());
}

template <typename A, typename B>
void check_eq(const A& a, const B& b, const char* ea, const char* eb, const char* file, int line) {
  if (!(a == b)) {
    std::ostringstream os;
    os << ea << " == " << eb << "  (ottenuto: " << a << ", atteso: " << b << ")";
    fail(file, line, os.str());
  }
}

}  // namespace qk_test

#define TEST(name)                                                  \
  static void name();                                               \
  static qk_test::Registrar registrar_##name(#name, name);          \
  static void name()

#define CHECK(cond)                                                 \
  do {                                                              \
    if (!(cond)) qk_test::fail(__FILE__, __LINE__, #cond);          \
  } while (0)

#define CHECK_EQ(a, b) qk_test::check_eq((a), (b), #a, #b, __FILE__, __LINE__)
